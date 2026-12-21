#include "dict/dict_session.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <utility>

#include "dict/dict_log.h"
#include "file_util.h"
#include "litehtml/encodings.h"
#include "litehtml/element.h"
#include "litehtml/render_item.h"

namespace dictapp {

namespace dict {

namespace {

double monotonic_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

void report(const Session::ProgressFn &progress, const std::string &stage) {
    if(progress) progress(stage);
}

int hex_digit(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string percent_decode(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for(size_t i = 0; i < s.size(); ++i) {
        if(s[i] == '%' && i + 2 < s.size()) {
            const int hi = hex_digit(s[i + 1]);
            const int lo = hex_digit(s[i + 2]);
            if(hi >= 0 && lo >= 0) {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

void collect_links(const litehtml::element::ptr &el, std::vector<EntryLink> &out) {
    if(!el) return;
    const char *tag = el->get_tagName();
    if(tag && std::strcmp(tag, "a") == 0) {
        const char *href = el->get_attr("href");
        if(href && *href) {
            EntryLink link;
            link.href = href;
            el->run_on_renderers([&](const std::shared_ptr<litehtml::render_item> &ri) {
                ri->get_rendering_boxes([&](const litehtml::position &box) {
                    litehtml::position q = box;
                    q.round();
                    const int x = (int)q.x;
                    const int y = (int)q.y;
                    const int w = (int)q.width;
                    const int h = (int)q.height;
                    if(w > 0 && h > 0) link.boxes.push_back({x, y, w, h});
                });
                return true;
            });
            if(!link.boxes.empty()) out.push_back(std::move(link));
        }
    }
    for(const auto &child : el->children()) collect_links(child, out);
}

}  // namespace

std::string resolve_link_target(const std::string &href) {
    size_t start = 0;
    while(start < href.size() &&
          (href[start] == ' ' || href[start] == '\t' || href[start] == '\r' ||
           href[start] == '\n'))
        ++start;
    const std::string h = href.substr(start);
    const size_t sep = h.find("://");
    if(sep == std::string::npos) return "";
    std::string scheme = h.substr(0, sep);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(),
                   [](unsigned char c) { return (char)tolower(c); });
    if(scheme != "entry" && scheme != "bword") return "";
    std::string target = h.substr(sep + 3);
    const size_t hash = target.find('#');
    if(hash != std::string::npos) target.resize(hash);
    return percent_decode(target);
}

Session::Session() = default;
Session::~Session() = default;

bool Session::open_index(const Dictionary &d, int width, int height, int font_px,
                         const ProgressFn &progress) {
    close();
    dict_ = d;
    width_ = width > 0 ? width : 1024;
    height_ = height > 0 ? height : 768;
    font_px_ = font_px > 0 ? font_px : 22;

    if(!dict_.ok()) {
        error_ = "这不是一个词典目录:" + dict_.dir;
        return false;
    }

    const double opened_at = monotonic_ms();

    report(progress, "打开索引");
    if(!mdx_.open(dict_.mdx_path)) {
        error_ = "打不开 mdx:" + mdx_.error();
        return false;
    }

    if(!dict_.mdd_path.empty()) {
        report(progress, "读取资源");
        has_mdd_ = mdd_.open(dict_.mdd_path);
        if(!has_mdd_) log_verbose("mdd 打不开,图片和内嵌字体都没有:%s", mdd_.error().c_str());
    }

    // CSS:同一份文本喂两个地方。@font-face 抽出来自己装字体(并从文本里剥掉),
    // 剩下的那份只用来挑默认 family —— litehtml 那份样式表是它自己顺着词条正文里的
    // <link> 走 import_css 读进去的,不走这里。
    report(progress, "读取样式");
    if(!dict_.css_path.empty()) {
        std::string text = read_whole_file(dict_.css_path);
        // 词典自带的 CSS 常有漏 '}' 的笔误,漏一个就能吞掉后面整块(万象指掌
        // Style0001.css 就是这么丢掉 img{max-width:100%} 的)。补平再往下走。
        braces_fixed_ = repair_css_braces(text);
        // 规则留着,下半段(load_fonts)照这份清单去 mdd 里掏字体。
        font_rules_ = extract_font_faces(text);
        css_ = std::move(text);
        default_family_ = widest_family_list(css_);
        if(braces_fixed_ > 0)
            log_verbose("CSS 补了 %zu 个 '}',剥掉 %zu 条 @font-face", braces_fixed_,
                        font_rules_.size());
        // 老写法是「有 css 且 有 mdd」才装字体,这里照旧 —— 少 mdd 就是没有内嵌字体。
        fonts_pending_ = has_mdd_;
    }
    if(default_family_.empty()) default_family_ = "sans-serif";

    apply_container();

    opened_ = true;
    open_ms_ = monotonic_ms() - opened_at;
    log_verbose("词典「%s」索引就绪 %.0f ms;%zu 条;待装内嵌字体 %zu 条规则", dict_.name.c_str(),
                open_ms_, mdx_.entry_count(), font_rules_.size());
    return true;
}

bool Session::load_fonts(const std::string &fallback_font, const std::string &extension_font,
                         const ProgressFn &progress) {
    if(!opened_) return false;
    if(!fonts_pending_) return true;
    fonts_pending_ = false;

    const double started = monotonic_ms();
    font_faces_ =
        fonts_.load(mdd_, font_rules_, fallback_font, extension_font, dict_.css_path);
    // 字体链整批换过了,容器里那条「默认正文链」得重指一遍 —— 上半段 apply_container
    // 拿到的还是一张空表(见 DictFontSet::set_default_family)。
    apply_container();
    font_ms_ = monotonic_ms() - started;
    log_verbose("词典「%s」内嵌字体 %zu 支 %.1f MB,耗时 %.0f ms", dict_.name.c_str(),
                font_faces_, (double)fonts_.bytes() / (1024.0 * 1024.0), font_ms_);
    return true;
}

bool Session::open(const Dictionary &d, const std::string &fallback_font,
                   const std::string &extension_font, int width, int height, int font_px,
                   const ProgressFn &progress) {
    if(!open_index(d, width, height, font_px, progress)) return false;
    load_fonts(fallback_font, extension_font, progress);
    return true;
}

void Session::close() {
    // 顺序要紧:文档先死,它析构时会调 delete_font;字体链是 DictFontSet::load() 里
    // 被 clear() 掉的,先清链会让那些 delete_font 打到已经失效的句柄上。
    doc_.reset();
    links_.clear();
    key_.clear();
    key_html_.clear();
    lookup_error_.clear();
    doc_height_ = 0;
    opened_ = false;
    has_mdd_ = false;
    font_faces_ = 0;
    braces_fixed_ = 0;
    css_.clear();
    default_family_ = "sans-serif";
    font_rules_.clear();
    fonts_pending_ = false;
    error_.clear();
    open_ms_ = font_ms_ = layout_ms_ = 0;
    reset_stats();
    // images_ 的缓存不清:资源名撞了也是同一张图,换词典重指来源即可(见它的注释)。
    images_.set_source(nullptr);
}

void Session::apply_container() {
    container_.set_fonts(&fonts_);
    container_.set_images(&images_);
    container_.set_resource_source(has_mdd_ ? &mdd_ : nullptr, dict_.dir);
    container_.set_viewport(width_, height_);
    container_.set_font_size(font_px_);
    // 必须排在 set_fonts 之后:set_fonts 会把字体集里那条「默认正文链」重指一遍。
    container_.set_default_family(default_family_);
    images_.set_source(has_mdd_ ? &mdd_ : nullptr);
}

bool Session::lookup(const std::string &key) {
    lookup_error_.clear();
    if(!opened_) return false;
    std::string html;
    if(!mdx_.lookup(key, html)) {
        // 「没有这个词」和「这一条读不出来」在这里分道:后者带原因,界面照原样念
        // 给用户听,而不是一律说「没有」。
        lookup_error_ = mdx_.last_lookup_error();
        return false;
    }
    key_ = key;
    key_html_ = std::move(html);
    const bool ok = build_document();
    if(!ok) lookup_error_ = error_;
    return ok;
}

void Session::relayout(int width, int height, int font_px) {
    width_ = width > 0 ? width : width_;
    height_ = height > 0 ? height : height_;
    font_px_ = font_px > 0 ? font_px : font_px_;
    if(!opened_) return;
    apply_container();
    // 字号/宽度是烘进布局的,所以这里是把文档整个重建一遍,不是「重排」。
    build_document();
}

bool Session::build_document() {
    // 旧文档先放掉:它析构会把它的字体句柄还回来。留着两个文档同时活着也不会出错
    // (句柄各自独立),但没这个必要 —— 而且重建正是「旧的一版不再需要了」。
    doc_.reset();
    links_.clear();
    doc_height_ = 0;
    if(!opened_ || key_html_.empty()) return false;

    const double started = monotonic_ms();
    doc_ = litehtml::document::createFromString(
        litehtml::estring(key_html_, litehtml::encoding::utf_8, litehtml::confidence::certain),
        &container_);
    if(!doc_) {
        error_ = "litehtml 建不出文档:" + key_;
        return false;
    }
    doc_->render(width_);
    doc_height_ = (int)doc_->height();
    links_.clear();
    collect_links(doc_->root(), links_);
    layout_ms_ = monotonic_ms() - started;
    log_verbose("词条「%s」排版 %.0f ms,版面 %d×%d", key_.c_str(), layout_ms_, width_,
                doc_height_);
    return true;
}

std::string Session::title() const {
    if(dict_.name.empty()) return key_;
    if(key_.empty()) return dict_.name;
    return dict_.name + " · " + key_;
}

std::vector<std::string> Session::prefix(const std::string &p, size_t limit) const {
    if(!opened_) return {};
    return mdx_.prefix(p, limit);
}

int Session::max_scroll() const {
    const int extra = doc_height_ - height_;
    return extra > 0 ? extra : 0;
}

void Session::draw(const Canvas &c, int scroll_y) {
    draw_region(c, std::max(0, std::min(scroll_y, max_scroll())));
}

void Session::draw_region(const Canvas &c, int doc_y) {
    if(!doc_ || c.pixels == nullptr) return;
    // 掉豆腐/缺图的计数按「这一版」算,所以先清零再画(不去累加历次滚动)。
    container_.reset_stats();
    container_.draw_document(doc_, c, doc_y);
    missing_glyphs_ = container_.missing_glyphs();
    missing_images_ = container_.missing_images();
}

void Session::reset_stats() {
    missing_glyphs_ = 0;
    missing_images_ = 0;
}

}  // namespace dict

}  // namespace dictapp
