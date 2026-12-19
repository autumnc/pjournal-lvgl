#pragma once

// FreeInkBook 的 RenderFont 走 FreeType 的实现。
//
// 上游自带的 TtfFont 基于 stb_truetype:要求整份字体文件常驻内存,对外只有
// ttf/ttc,不认 OTF(CFF)。阅读器要挂十几 MB 的中文字体、还要能吃 otf,所以换成
// FreeType 自己实现同一套接口。
//
// 用法上有一条铁律:排版量宽度和渲染画字形必须用**同一个 FontChain 实例**,也
// 就是同一批 FreeTypeFont 对象。advance 用 FT_Load_Glyph 的 horiAdvance 算,位图
// 也用同一个 face、同一个 FT_Set_Pixel_Sizes 出来的 —— 换一个实例就换了一份
// 度量,量出来的位置和画出来的位置对不上,整页文字会错位。字体文件路径要喂给
// layoutGenerationHash(),换字体等于换排版。

#include "BookFont.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dictapp {

namespace reader {

class FreeTypeFont : public freeink::book::RenderFont {
public:
    FreeTypeFont();
    ~FreeTypeFont() override;
    FreeTypeFont(const FreeTypeFont &) = delete;
    FreeTypeFont &operator=(const FreeTypeFont &) = delete;

    // path 是 ttf/otf/ttc。face_index 给 ttc 选其中一支,单字体文件填 0。
    bool init(const std::string &path, int face_index = 0);
    // 从内存里建 face —— 书内嵌的 @font-face 就是这么装进来的(先按 ZIP 取字节、
    // 再去混淆)。**FreeType 只是借用这块内存**,调用方必须让它活到 face 销毁为止。
    bool initMemory(const uint8_t *data, size_t len, int face_index = 0);
    bool ready() const;
    // 文件路径;从内存建出来的报 "(embedded)"。
    const std::string &path() const;
    // 把当前 face 的表导出成标准 sfnt(TTF/OTF)字节。WOFF/WOFF2 解压一次后存到
    // 磁盘,下次就能 mmap 直接用,不必再让 FreeType 解压一遍。
    bool exportSfnt(std::vector<uint8_t> &out);
    // 这支字体是粗体。两个判据取或:FreeType 的 FT_STYLE_FLAG_BOLD,以及 OS/2 的
    // usWeightClass ≥ 600 —— 后者不能省,设备 ~/.fonts 的 Go-Lava-NF-B.ttf 重量 700
    // 却没设 bold 位。挑系统兜底字体时拿它把粗体那支排到最后,比按字体名猜可靠。
    bool bold() const;

    // — RenderFont —
    bool hasGlyph(uint32_t codepoint) const override;

    // — BookFont —
    int16_t advance(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) override;
    int16_t lineHeight(uint16_t sizePx) override;
    int16_t ascent(uint16_t sizePx) override;
    int16_t kerning(uint32_t left, uint32_t right, uint16_t sizePx,
                    uint8_t styleFlags) override;
    uint32_t ligature(uint32_t left, uint32_t right, uint8_t styleFlags) override;

    // 位图在本字体下一次 rasterize() 之前有效(BookFont.h 的约定):拿到就立刻
    // 画完,不要跨字符留着。渲染线程独占调用它,排版线程不碰。
    const freeink::book::GlyphBitmap *rasterize(uint32_t codepoint, uint16_t sizePx) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace reader

}  // namespace dictapp
