#pragma once

// 一套阅读字体:正文字体 + 可选的粗体 + 可选的中文兜底,以及它们组成的
// FontChain。
//
// 为什么非要包一层:FreeInkBook 量宽度走 BookFont、栅格化走 RenderFont,而
// FontChain 会按码点逐字挑 face。排版和渲染**必须是同一个 ReadingFont 实例** ——
// 各自建一套就会量出两套度量,整页文字错位。所以这里把「谁活着」这件事收进一个
// 对象:face 归它所有,chain 只是往它们身上挂裸指针。
//
// fingerprint() 要喂给 layoutGenerationHash():换字体等于换排版,缓存的键里
// 必须带上它。

#include "engine/font_chain.h"
#include "engine/free_type_font.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dictapp {

namespace reader {

class ReadingFont {
public:
    // regular 必需;bold 和 fallback 给空串就是不挂。fallback 的典型用法是
    // 「西文字体 + 一支认中文的」,生僻字不掉豆腐。
    //
    // 注意行高/基线取自第一支挂上去的字体(FontChain 的约定),所以中英混排要
    // 稳,regular 最好本来就认中文 —— 拿纯西文字体当 regular 时,行高按西文算,
    // 中文行距可能偏紧。
    bool load(const std::string &regular, const std::string &bold = "",
              const std::string &fallback = "");
    // 再挂一支从内存来的 face(书自带的 @font-face)。blob 交给本对象持有 ——
    // FreeType 借的就是这块内存,必须活到 face 销毁。第一支挂进来的决定行高/基线。
    bool add_face_memory(std::vector<uint8_t> blob, uint8_t styleFlags);
    // 再挂一支**别人持有**的 face(内嵌族的链尾挂阅读字体当兜底:族里缺字形时
    // 落回阅读字体,这是 FontChain 本来的语义)。face 必须活得比本对象久。
    bool add_borrowed_face(freeink::book::RenderFont *face, uint8_t styleFlags);
    // 放手所有 face。顺序要紧:先拆 chain(它存的是裸指针),再放 face。
    void clear();
    bool ready() const { return !faces_.empty(); }

    FontChain &chain() { return chain_; }
    uint32_t fingerprint() const { return fingerprint_; }

    // 链上第一支(决定行高/基线的那支),给要拿它当兜底的族用。
    freeink::book::RenderFont *primary_face();
    uint8_t primary_style() const;

    // 实际挂上的那几支(路径)。给设置界面显示和排错用。
    const std::vector<std::string> &loaded_paths() const { return loaded_paths_; }
    bool covers(uint32_t codepoint) { return chain_.covers(codepoint); }

private:
    // 成员顺序即析构顺序的逆序(它们按声明顺序构造、逆序析构),这里的排布是
    // 刻意对的:chain_ 里存的是 faces_ 里那些对象的裸指针,必须最先没;faces_ 里
    // 的 FreeType face 借的是 blobs_ 的字节,所以 faces_ 必须比 blobs_ 先没。
    std::vector<std::vector<uint8_t>> blobs_;
    std::vector<uint8_t> styles_;  // 与 faces_ 一一对应
    std::vector<std::unique_ptr<FreeTypeFont>> faces_;
    FontChain chain_;
    std::vector<std::string> loaded_paths_;
    uint32_t fingerprint_ = 0;
};

}  // namespace reader

}  // namespace dictapp
