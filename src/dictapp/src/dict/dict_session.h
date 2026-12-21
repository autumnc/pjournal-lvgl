#pragma once

#include <functional>
#include <string>
#include <vector>

#include "dict/css_fontface.h"
#include "dict/dict_canvas.h"
#include "dict/dict_container.h"
#include "dict/dictionary.h"
#include "dict/dict_font_set.h"
#include "dict/image_cache.h"
#include "dict/mdx_dict.h"
#include "litehtml/document.h"

namespace dictapp {

namespace dict {

// 词条正文里的一个链接:目标 href 加上它在文档坐标系里的若干矩形(折行的行内
// 链接会有多个框)。
struct LinkBox {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct EntryLink {
    std::string href;
    std::vector<LinkBox> boxes;
};

// 把 <a href> 解成可以喂给 lookup() 的词条名;不是词条链接(别的协议、页内锚点、
// 空 href)就返回空串。
std::string resolve_link_target(const std::string &href);

// 当前打开的词典 + 当前这一篇词条。字体的字节、图片缓存、litehtml 文档、排版结果
// 全归它 —— 界面层只问「现在这篇多高」「卷到第几像素画一版」。
//
// 装载**分两段**,因为两段的代价差一个量级(万象指掌在设备上索引几秒、内嵌字体
// 十几秒):open_index 建索引,CSS 一读完 `opened()` 就为真;load_fonts 再去 mdd 里
// 掏字体。搜索屏只要第一段(能打字、列候选),词条屏要两段都完(没字体链正文是豆腐)。
//
// 线程约定 —— 这个类自己不加锁,靠调用方把两类操作隔开:
//   * open_index / load_fonts / lookup / relayout 会改内部状态,只在**同一个工作
//     线程**上调(界面层把它们串成一条队列跑,见 ui_dict);
//   * draw / prefix / *height 只在主线程上调;
//   * 上层用一个「忙」标志保证这两组永远不会同时发生。
// 这样做的理由很实际:litehtml 建文档、FreeType 建 face 都是重活,放主线程上会把
// 界面冻住好几秒;而加锁保护整个文档只会把两边一起拖慢。
//
// **唯一的一条让路**:load_fonts 那一段只碰 fonts_ / container_ / font_faces_ /
// font_ms_,不碰 dict_ / mdx_ / images_。所以这一段跑着的时候,主线程照样可以调
// prefix() / entry_count() / dict() —— 搜索屏就是靠这条在装字体的十几秒里保持可用。
// 除这三样以外的任何东西,那段窗口里都不能碰。
class Session {
public:
    // 装载进度。走的是工作线程,实现里**不能碰界面对象** —— 界面层的做法是投进
    // app_post 那条主线程队列(见 ui_entry)。
    using ProgressFn = std::function<void(const std::string &stage)>;

    Session();
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // 第一段:mdx 建索引 → mdd 建索引 → 读并修 CSS → 建容器。完了 opened() 为真,
    // prefix() / entry_count() / dict() / title() 都能用,搜索屏就能开工了。
    // 失败给 false,原因在 error()。
    bool open_index(const Dictionary &d, int width, int height, int font_px,
                    const ProgressFn &progress);

    // 第二段:把每条 @font-face 指向的字体从 mdd 取出来建 face,再把容器的字体链
    // 重指一遍。fallback_font / extension_font 是系统字体路径(见 find_fallback_font /
    // find_extension_font),空串就是没有。
    // 没打开、或这部词典根本没有内嵌字体(没有 mdd / 没有 css)时直接返回 true。
    // 上面那条「让路」约定说的就是这一段。
    bool load_fonts(const std::string &fallback_font, const std::string &extension_font,
                    const ProgressFn &progress);

    // 两段一次做完。主机侧的测试、以及不需要「先给搜索屏」的调用方用它;
    // 界面层走上面那两段,好让索引一好就把搜索屏放出来。
    bool open(const Dictionary &d, const std::string &fallback_font,
              const std::string &extension_font, int width, int height, int font_px,
              const ProgressFn &progress);

    // 放掉文档、字体、两个索引。换词典前先 close,否则旧文档的 delete_font 会打到
    // 已经被 load() 清空的字体链上(链是按 family 名缓存的裸指针)。
    void close();

    bool opened() const { return opened_; }
    const std::string &error() const { return error_; }
    const Dictionary &dict() const { return dict_; }
    bool has_resources() const { return has_mdd_; }

    // 查一个词条并排好版。查不到给 false(前缀候选另问 prefix())。@@@LINK 在
    // MdxDict 里已经跟到底。
    bool lookup(const std::string &key);
    // 当前词条的名字(查不到时是上次查的那个)。
    const std::string &key() const { return key_; }
    // 当前词条正文里的链接,按文档顺序排。排版时一起提出来,界面按 Tab 轮着选。
    const std::vector<EntryLink> &links() const { return links_; }
    // 上一次 lookup 失败的原因。空 = 这部词典里就是没这个词;非空 = 读不出来
    // (LZO 正文、加密、@@@LINK 成环、文档建不起来…),该照原样告诉用户。
    const std::string &lookup_error() const { return lookup_error_; }
    // 「词典名 · 词条名」,词条视图的标题行直接用。
    std::string title() const;

    // 视口或字号变了重排。字号是烘进布局的,所以改字号等于把文档重建一遍。
    void relayout(int width, int height, int font_px);

    // 以 p 开头的词,最多 limit 条(搜索框的候选)。
    std::vector<std::string> prefix(const std::string &p, size_t limit) const;

    // 词条总量。搜索屏拿它显示「共 N 条」;0 表示还没打开。
    size_t entry_count() const { return opened_ ? mdx_.entry_count() : 0; }

    // 正文那条默认字体链(CSS 里逗号最多的那条 font-family)。诊断用:链上挂了哪
    // 几支、逐码点落在第几支,都是拿它去问 DictFontSet 的。
    const std::string &default_family() const { return default_family_; }

    int doc_height() const { return doc_height_; }
    int viewport_height() const { return height_; }
    int viewport_width() const { return width_; }
    int font_px() const { return font_px_; }
    // 还能往下卷多少像素。文档比视口矮就是 0。
    int max_scroll() const;

    // 把当前词条画到画布上。画布尺寸必须等于视口(container 的 viewport 是排版时
    // 定下的,画布跟着它走)。scroll_y 自动夹进 [0, max_scroll()]。
    void draw(const Canvas &c, int scroll_y);
    // 局部重画:画布可以是视口里的一条(比如滚动后新露出来的那条),doc_y 是这条
    // 画布顶行对应的文档坐标(不夹取 —— 滚动增量重画要画到 max_scroll 以下)。
    void draw_region(const Canvas &c, int doc_y);

    // 上一版画完的缺字/缺图数(诊断)。reset_stats 只在「换了一版要重新数」时调。
    size_t missing_glyphs() const { return missing_glyphs_; }
    size_t missing_images() const { return missing_images_; }
    void reset_stats();

    // 装载/排版耗时(毫秒)。设备上首屏卡不卡就看这几个数。open_ms 只是第一段
    // (索引),font_ms 是第二段(内嵌字体)—— 拆开记正是因为两段差一个量级。
    double open_ms() const { return open_ms_; }
    double font_ms() const { return font_ms_; }
    double layout_ms() const { return layout_ms_; }
    // 内嵌字体支数与常驻字节(内存预算的依据)。
    size_t font_faces() const { return font_faces_; }
    size_t font_bytes() const { return fonts_.bytes(); }
    // 图片缓存的常驻字节,以及把它放掉。设置屏的「清缓存」用它。
    size_t image_bytes() const { return images_.bytes(); }
    void clear_images() { images_.clear(); }

private:
    bool build_document();
    void apply_container();

    Dictionary dict_;
    bool opened_ = false;
    bool has_mdd_ = false;
    std::string error_;

    MdxDict mdx_;
    MdxDict mdd_;

    std::string css_;  // 剥掉 @font-face 之后的那份(只用来挑默认 family)
    size_t braces_fixed_ = 0;
    std::string default_family_ = "sans-serif";
    // open_index 抽出来的 @font-face,留给 load_fonts 用 —— 两段之间不重读 css。
    std::vector<FontFaceRule> font_rules_;
    // 「还有字体没装」。没有 mdd 或没有 css 的词典这一步是空的,不必再走一趟。
    bool fonts_pending_ = false;

    DictFontSet fonts_;
    size_t font_faces_ = 0;

    ImageCache images_;
    DictContainer container_;

    std::string key_;
    std::string key_html_;  // 上次查到的正文 —— 重排时不用回 mdd 再取一遍
    std::string lookup_error_;
    litehtml::document::ptr doc_;
    std::vector<EntryLink> links_;

    int font_px_ = 22;
    int width_ = 1024;
    int height_ = 768;
    int doc_height_ = 0;

    size_t missing_glyphs_ = 0;
    size_t missing_images_ = 0;
    double open_ms_ = 0;
    double font_ms_ = 0;
    double layout_ms_ = 0;
};

}  // namespace dict

}  // namespace dictapp
