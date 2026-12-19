#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dict/dict_canvas.h"
#include "engine/font_chain.h"
#include "litehtml/document.h"
#include "litehtml/document_container.h"

namespace dictapp {

namespace dict {

class DictFontSet;
class ImageCache;
class MdxDict;

// litehtml 的 document_container 实现:把 litehtml 排好的版落到一块 ARGB8888 画布上。
//
// 和 FreeInkBook 那条路不一样 —— 那边排版是自家引擎、只把结果交给 LVGL 画;词典这边
// 排版是 litehtml、栅格化是 FreeType,整个都落在我们自己的画布上,LVGL 只负责最后把
// 画布推上屏。好处是主机上不开图形界面也能把一页画出来存成 PNG(见 tests/host)。
//
// 画布只开视口那么大(1024×768 ARGB8888 ≈ 3MB),不是整篇文档那么大 —— 词条动辄
// 几千像素高,整页开会到几十 MB。滚动时重画一遍可见部分,litehtml 会用我们传进去的
// clip 把不可见的子树剪掉。
class DictContainer : public litehtml::document_container {
public:
    DictContainer();
    ~DictContainer() override;

    void set_fonts(DictFontSet *fonts);
    void set_images(ImageCache *images) { images_ = images; }
    // import_css 用:mdd 是词典资源(dir 取同目录的 .css)。
    void set_resource_source(const MdxDict *mdd, const std::string &dir) {
        mdd_ = mdd;
        base_dir_ = dir;
    }

    int font_size() const { return font_px_; }
    void set_font_size(int px) { font_px_ = px; }
    void set_viewport(int w, int h) {
        width_ = w;
        height_ = h;
    }
    // get_default_font_name 回给 litehtml 的那个。litehtml 只在没有 font-family 时问它。
    // 它同时也是字体集里那条「默认正文链」—— family 名匹配不到内嵌字体时退到它。
    void set_default_family(const std::string &f);

    // 把一页画到画布上。scroll_y 是正文已经卷上去的像素数,画布尺寸即视口。
    // 每次调用重置 clip 栈 —— litehtml 的 set_clip/del_clip 在一次 draw 里配平。
    void draw_document(const litehtml::document::ptr &doc, const Canvas &canvas, int scroll_y);

    // 上一页画完后,落在画布外的字/图有多少(诊断用:掉豆腐、资源找不到)。
    size_t missing_glyphs() const { return missing_glyphs_; }
    size_t missing_images() const { return missing_images_; }
    void reset_stats() {
        missing_glyphs_ = 0;
        missing_images_ = 0;
    }

    // ——— litehtml::document_container ———
    litehtml::uint_ptr create_font(const litehtml::font_description &descr,
                                   const litehtml::document *doc,
                                   litehtml::font_metrics *fm) override;
    void delete_font(litehtml::uint_ptr hFont) override;
    litehtml::pixel_t text_width(const char *text, litehtml::uint_ptr hFont) override;
    void draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr hFont,
                   litehtml::web_color color, const litehtml::position &pos) override;
    litehtml::pixel_t pt_to_px(float pt) const override;
    litehtml::pixel_t get_default_font_size() const override;
    const char *get_default_font_name() const override;
    void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &marker) override;
    void load_image(const char *src, const char *baseurl, bool redraw_on_ready) override;
    void get_image_size(const char *src, const char *baseurl, litehtml::size &sz) override;
    void draw_image(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                    const std::string &url, const std::string &base_url) override;
    void draw_solid_fill(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                         const litehtml::web_color &color) override;
    void draw_linear_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                              const litehtml::background_layer::linear_gradient &gradient) override;
    void draw_radial_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                              const litehtml::background_layer::radial_gradient &gradient) override;
    void draw_conic_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                             const litehtml::background_layer::conic_gradient &gradient) override;
    void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &borders,
                      const litehtml::position &draw_pos, bool root) override;

    void set_caption(const char *caption) override;
    void set_base_url(const char *base_url) override;
    void link(const std::shared_ptr<litehtml::document> &doc,
              const litehtml::element::ptr &el) override;
    void on_anchor_click(const char *url, const litehtml::element::ptr &el) override;
    void on_mouse_event(const litehtml::element::ptr &el, litehtml::mouse_event event) override;
    void set_cursor(const char *cursor) override;
    void transform_text(std::string &text, litehtml::text_transform tt) override;
    void import_css(std::string &text, const std::string &url, std::string &baseurl) override;
    void set_clip(const litehtml::position &pos,
                  const litehtml::border_radiuses &bdr_radius) override;
    void del_clip() override;
    void get_viewport(litehtml::position &viewport) const override;
    litehtml::element::ptr create_element(const char *tag_name,
                                          const litehtml::string_map &attributes,
                                          const std::shared_ptr<litehtml::document> &doc) override;
    void get_media_features(litehtml::media_features &media) const override;
    void get_language(std::string &language, std::string &culture) const override;
    void split_text(const char *text, const std::function<void(const char *)> &on_word,
                    const std::function<void(const char *)> &on_space) override;

    // 点击命中的链接(由 on_anchor_click 记下)。词条视图轮询它做跳转 —— v1 只记不跳。
    const std::string &last_anchor() const { return last_anchor_; }

private:
    // 一个 font_description 对应的一支链 + 字号 + 样式位。litehtml 按 descr.hash()
    // 去重,所以同一份字体描述只会调一次 create_font。
    struct FontSlot {
        reader::FontChain *chain = nullptr;
        int px = 0;
        uint8_t style = 0;
    };

    const FontSlot *slot_of(litehtml::uint_ptr hFont) const;
    // 当前生效的裁剪矩形:hdc 是画布,栈空就是整个视口。
    Clip current_clip(const Canvas &canvas) const;
    // 画一页之前的准备:清空 clip 栈。跟 hdc 无关,单独一个口子给 draw_document 用。
    void begin_frame();

    DictFontSet *fonts_ = nullptr;
    ImageCache *images_ = nullptr;
    const MdxDict *mdd_ = nullptr;
    std::string base_dir_;

    int font_px_ = 22;
    int width_ = 1024;
    int height_ = 768;
    std::string default_family_ = "sans-serif";

    std::map<litehtml::uint_ptr, std::unique_ptr<FontSlot>> fonts_by_handle_;
    std::vector<Clip> clips_;

    size_t missing_glyphs_ = 0;
    size_t missing_images_ = 0;
    std::string last_anchor_;
    std::string base_url_;
};

}  // namespace dict

}  // namespace dictapp
