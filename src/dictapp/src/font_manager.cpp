#include "font_manager.h"

#include "util.h"

#include <lvgl.h>
#include <src/libs/freetype/lv_freetype.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>

namespace dictapp {

FontManager g_fonts;

static bool font_ext(const std::string &p) {
    const size_t dot = p.rfind('.');
    if(dot == std::string::npos) return false;
    std::string e = p.substr(dot);
    std::transform(e.begin(), e.end(), e.begin(),
                   [](unsigned char c) { return (char)tolower(c); });
    return e == ".ttf" || e == ".otf" || e == ".ttc";
}

void FontManager::scan(const std::string &dir) {
    fonts_.clear();
    std::vector<std::string> dirs{dir};
    // 用下标遍历而不是迭代器:循环里会往 dirs 里塞子目录,范围 for 的迭代器
    // 一 reallocate 就废了。
    for(size_t di = 0; di < dirs.size(); ++di) {
        DIR *d = opendir(dirs[di].c_str());
        if(!d) continue;
        while(dirent *de = readdir(d)) {
            const std::string name = de->d_name;
            if(name.empty() || name[0] == '.') continue;
            const std::string path = dirs[di] + "/" + name;
            struct stat st {};
            if(stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                dirs.push_back(path);
            } else if(font_ext(path)) {
                fonts_.push_back({path, name});
            }
        }
        closedir(d);
    }
    std::sort(fonts_.begin(), fonts_.end(),
              [](const auto &a, const auto &b) { return a.name < b.name; });
    fallback_chain_.clear();
    fallback_primary_.clear();
    fallback_resolved_ = false;
}

void FontManager::scan_defaults() {
    const char *env = getenv("READER_FONT_DIR");
    if(env && *env) {
        scan(env);
        return;
    }
    // 先扫当前用户的 ~/.fonts,一支都没找到才退到系统的 —— 用户装的那支按
    // APPS.md 的约定应该赢。
    scan(home_dir() + "/.fonts");
    if(!fonts_.empty()) return;
    scan("/usr/share/fonts");
}

// 这个字体认下 probes 里几个码位。挑回退字体要靠「认下几个」来排序,
// 不是简单的是/否 —— 同一档里覆盖广的该排在前面。
static int face_cover_count(const std::string &path, const uint32_t *codepoints, size_t count) {
    if(path.empty()) return 0;
    FT_Library lib = nullptr;
    if(FT_Init_FreeType(&lib) != 0) return 0;
    FT_Face face = nullptr;
    int hits = 0;
    if(FT_New_Face(lib, path.c_str(), 0, &face) == 0) {
        for(size_t i = 0; i < count; ++i) {
            if(FT_Get_Char_Index(face, codepoints[i]) != 0) ++hits;
        }
        FT_Done_Face(face);
    }
    FT_Done_FreeType(lib);
    return hits;
}

bool FontManager::supports_cjk(const std::string &path) const {
    static const uint32_t probe[] = {0x4E2D, 0x3002};  // 中 。
    return face_cover_count(path, probe, 2) > 0;
}

bool FontManager::supports_symbols(const std::string &path) const {
    static const uint32_t probe[] = {0x2713, 0x2714, 0x2717};  // ✓ ✔ ✗
    return face_cover_count(path, probe, 3) > 0;
}

static bool nerd_font_name(const std::string &name) {
    std::string lower;
    lower.reserve(name.size());
    for(char c : name) lower += (char)tolower((unsigned char)c);
    return lower.find("nerd") != std::string::npos || lower.find("nf-") != std::string::npos ||
           lower.find("-nf") != std::string::npos;
}

// 生僻字探针。CJK 扩展区横跨好几个平面,字体厂商也就按平面分文件 —— 设备上的
// 中华书宋就是 Plane02 管 02 平面、Plane00 管 03 平面。按平面分组,每组各挑一
// 支:组内认下的探针多的优先,一样多取文件小的。
static const uint32_t kRarePlane2[] = {
    0x20000,  // 扩展 B
    0x2A700,  // 扩展 C
    0x2B740,  // 扩展 D
    0x2EBF0,  // 扩展 I
    0x2F800,  // 兼容汉字补充
};
static const uint32_t kRarePlane3[] = {
    0x30000,  // 扩展 G
    0x31350,  // 扩展 H
};

std::vector<std::string> FontManager::pick_wide(const std::string &primary) const {
    static const uint32_t *const groups[] = {kRarePlane2, kRarePlane3};
    static const size_t group_n[] = {sizeof kRarePlane2 / sizeof *kRarePlane2,
                                     sizeof kRarePlane3 / sizeof *kRarePlane3};
    std::vector<std::string> picked;
    for(size_t g = 0; g < sizeof groups / sizeof *groups; ++g) {
        std::string best;
        int best_hits = 0;
        long best_size = 0;
        for(const auto &f : fonts_) {
            if(f.path == primary) continue;
            bool used = false;
            for(const auto &p : picked) used = used || p == f.path;
            if(used) continue;
            int hits = face_cover_count(f.path, groups[g], group_n[g]);
            if(hits == 0) continue;
            struct stat st {};
            long size = stat(f.path.c_str(), &st) == 0 ? (long)st.st_size : 0;
            if(best.empty() || hits > best_hits || (hits == best_hits && size < best_size)) {
                best = f.path;
                best_hits = hits;
                best_size = size;
            }
        }
        if(!best.empty()) picked.push_back(best);
    }
    return picked;
}

// 雾凇 emoji 候选(opencc emoji.txt)落在 U+1F000 以上或 2600 区,主字体和生僻字
// 平面都不含;不单独挂一档就是豆腐。设备上彩色档是 CBDT 的 NotoColorEmoji,靠
// LVGL 本地 freetype 补丁转 ARGB8888 绘制;单色档兜住彩色字体缺的码位。
static const uint32_t kEmojiProbe[] = {
    0x1F600, 0x1F44D, 0x1F389, 0x2764, 0x1F60A,  // 😀 👍 🎉 ❤ 😊
};

static bool face_has_color(const std::string &path) {
    FT_Library lib = nullptr;
    if(FT_Init_FreeType(&lib) != 0) return false;
    FT_Face face = nullptr;
    bool color = false;
    if(FT_New_Face(lib, path.c_str(), 0, &face) == 0) {
        color = FT_HAS_COLOR(face) != 0;
        FT_Done_Face(face);
    }
    FT_Done_FreeType(lib);
    return color;
}

std::string FontManager::pick_emoji(const std::string &primary, bool want_color,
                                    const std::string &exclude) const {
    std::string best;
    int best_hits = 0;
    long best_size = 0;
    for(const auto &f : fonts_) {
        if(f.path == primary || f.path == exclude) continue;
        if(face_has_color(f.path) != want_color) continue;
        int hits = face_cover_count(f.path, kEmojiProbe, sizeof kEmojiProbe / sizeof *kEmojiProbe);
        if(hits < 3) continue;
        struct stat st {};
        long size = stat(f.path.c_str(), &st) == 0 ? (long)st.st_size : 0;
        if(best.empty() || hits > best_hits || (hits == best_hits && size < best_size)) {
            best = f.path;
            best_hits = hits;
            best_size = size;
        }
    }
    return best;
}

std::string FontManager::pick_symbol(const std::string &primary) const {
    static const char *k_icon_font_name = "NF-Propo.ttf";
    for(const auto &f : fonts_) {
        if(f.path == primary) continue;
        if(f.name == k_icon_font_name && supports_symbols(f.path)) return f.path;
    }

    std::string best;
    long best_size = 0;
    bool best_nerd = false;
    for(const auto &f : fonts_) {
        if(f.path == primary || !supports_symbols(f.path)) continue;
        struct stat st {};
        long size = stat(f.path.c_str(), &st) == 0 ? (long)st.st_size : 0;
        bool nerd = nerd_font_name(f.name);
        if(best.empty() || (nerd != best_nerd ? nerd : size < best_size)) {
            best = f.path;
            best_size = size;
            best_nerd = nerd;
        }
    }
    return best;
}

// rime 符号表里的传统符号块:emoji 字体只收编一部分,其余(杂项符号、麻将象棋、
// 乐谱、扩展拉丁/箭头、CJK 兼容区)要靠专项字体补。每档用只有该档字体才认的
// 探针去挑,挑到才挂;字体没装就跳过。
struct ProbeSet {
    const uint32_t *cp;
    size_t count;
    int min_hits;
};

static const uint32_t kProbeMisc[] = {0x269D, 0x26E3, 0x26E8, 0x26FB};    // ⚝ ⛣ ⛨ ⛻
static const uint32_t kProbeSmp[] = {0x1F000, 0x1F004, 0x2654, 0x265A};   // 🀀 🀄 ♔ ♚
static const uint32_t kProbeMusic[] = {0x1D11E, 0x1D122, 0x266D};         // 𝄞 𝄢 ♭
static const uint32_t kProbeLatin[] = {0x1E00, 0x0251, 0x0276, 0x21E0};   // Ḁ ɑ ɶ ⇠
static const uint32_t kProbeLatin2[] = {0x1D89, 0x1D92, 0x1D8D, 0xA75B};  // ᶉ ᶒ ᶍ ꝛ
static const uint32_t kProbeCjkCompat[] = {
    0x32C0, 0x33E0, 0x3358, 0x3380, 0x3131, 0xFF66, 0x3105, 0x31C0,
    // ㋀ ㏠ ㍘ ㎀ ㄱ ｦ ㄅ ㇀
};
static const ProbeSet k_extra_probes[] = {
    {kProbeMisc, sizeof kProbeMisc / sizeof *kProbeMisc, 3},
    {kProbeSmp, sizeof kProbeSmp / sizeof *kProbeSmp, 3},
    {kProbeMusic, sizeof kProbeMusic / sizeof *kProbeMusic, 3},
    {kProbeLatin, sizeof kProbeLatin / sizeof *kProbeLatin, 4},
    {kProbeLatin2, sizeof kProbeLatin2 / sizeof *kProbeLatin2, 4},
    {kProbeCjkCompat, sizeof kProbeCjkCompat / sizeof *kProbeCjkCompat, 7},
};

static std::string pick_probe_font(const std::vector<FontInfo> &fonts,
                                   const std::vector<std::string> &chain,
                                   const std::string &primary, const ProbeSet &set) {
    std::string best;
    int best_hits = 0;
    long best_size = 0;
    for(const auto &f : fonts) {
        if(f.path == primary) continue;
        bool used = false;
        for(const auto &p : chain) used = used || p == f.path;
        if(used) continue;
        int hits = face_cover_count(f.path, set.cp, set.count);
        if(hits < set.min_hits) continue;
        struct stat st {};
        long size = stat(f.path.c_str(), &st) == 0 ? (long)st.st_size : 0;
        if(best.empty() || hits > best_hits || (hits == best_hits && size < best_size)) {
            best = f.path;
            best_hits = hits;
            best_size = size;
        }
    }
    return best;
}

// 回退链按「先补生僻字、后补符号、再彩色 emoji、最后单色 emoji」排,最后再按探针
// 补专项符号字体。每一级挑不到就少挂一跳。
std::vector<std::string> FontManager::pick_fallbacks(const std::string &primary) const {
    std::vector<std::string> chain;
    auto append_unused = [&chain](const std::string &p) {
        if(p.empty()) return;
        bool used = false;
        for(const auto &c : chain) used = used || c == p;
        if(!used) chain.push_back(p);
    };
    // 主字体不认中文时先挂一支中文兜底,别让界面整片豆腐。
    if(!supports_cjk(primary)) {
        const std::string cjk = first_cjk_font();
        if(!cjk.empty() && cjk != primary) chain.push_back(cjk);
    }
    for(const auto &p : pick_wide(primary)) append_unused(p);
    append_unused(pick_symbol(primary));
    append_unused(pick_emoji(primary, true, ""));
    append_unused(pick_emoji(primary, false, ""));
    // 扩展符号字体排在 emoji 之后:emoji 已经能画的保持原样,这里只补前面所有
    // 字体都不认的码位。
    for(const auto &ps : k_extra_probes) {
        append_unused(pick_probe_font(fonts_, chain, primary, ps));
    }
    return chain;
}

std::string FontManager::first_cjk_font() const {
    // 探针命中最多的那支:同样是「认中文」,覆盖广的当回退更值。
    std::string best;
    int best_hits = 0;
    static const uint32_t probe[] = {0x4E2D, 0x3002, 0x4EBA, 0x56FD, 0x65E5};
    for(const auto &f : fonts_) {
        const int hits = face_cover_count(f.path, probe, sizeof probe / sizeof *probe);
        if(hits > best_hits) {
            best_hits = hits;
            best = f.path;
        }
    }
    return best;
}

std::string FontManager::default_font_path() const {
    const std::string cjk = first_cjk_font();
    if(!cjk.empty()) return cjk;
    if(!fonts_.empty()) return fonts_.front().path;
    return "";
}

lv_font_t *FontManager::create_one(const std::string &path, int size, FontStyle style) {
    if(path.empty()) return nullptr;
    auto key = std::make_tuple(path, size, (int)style);
    auto it = loaded_.find(key);
    if(it != loaded_.end()) return it->second;
    lv_freetype_font_style_t fs = LV_FREETYPE_FONT_STYLE_NORMAL;
    if(style == FontStyle::Bold) fs = LV_FREETYPE_FONT_STYLE_BOLD;
    else if(style == FontStyle::Italic) fs = LV_FREETYPE_FONT_STYLE_ITALIC;
    lv_font_t *font = lv_freetype_font_create(path.c_str(), LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                              (uint32_t)size, fs);
    if(!font) return nullptr;
    loaded_[key] = font;
    return font;
}

lv_font_t *FontManager::create(const std::string &path, int size, FontStyle style) {
    if(path.empty()) return nullptr;
    if(!fallback_resolved_ || fallback_primary_ != path) {
        fallback_resolved_ = true;
        fallback_primary_ = path;
        fallback_chain_ = pick_fallbacks(path);
    }
    lv_font_t *font = create_one(path, size, style);
    if(!font) return nullptr;
    // 整条链在这里一次挂完,create_one 自己不再往下挂:两跳互相指的话
    // lv_font_get_glyph_dsc 里的 while(f) f = f->fallback 就转不出来了。
    // 倒着串,先把链尾接好。
    lv_font_t *tail = nullptr;
    for(size_t i = fallback_chain_.size(); i-- > 0;) {
        const std::string &p = fallback_chain_[i];
        if(p == path) continue;
        lv_font_t *fb = create_one(p, size, FontStyle::Normal);
        if(!fb || fb == font) continue;
        fb->fallback = tail;
        tail = fb;
    }
    if(tail) font->fallback = tail;
    return font;
}

lv_font_t *FontManager::load(const std::string &path, int size, FontStyle style) {
    lv_font_t *font = create(path, size, style);
    if(!font) return nullptr;
    current_ = font;
    current_path_ = path;
    current_size_ = size;
    return current_;
}

FontManager::~FontManager() {
    for(auto &p : loaded_) {
        if(p.second) lv_freetype_font_delete(p.second);
    }
}

}  // namespace dictapp
