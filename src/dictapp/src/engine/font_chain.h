#pragma once

// 逐码点挑 face 的字体链。
//
// 语义与 FreeInkBook 的 FontChain 一致(见 vendored 的
// book/include/render/TtfFont.h),但那份的实现埋在 TtfFont.cpp 里,连带
// stb_truetype 和整个 FreeInkBook 库 —— 我们只要链本身,所以照它的规则实现一份,
// 只依赖 BookFont.h 这个纯接口头。
//
// 挑 face 的规则(与上游一致):hasGlyph 的里头按 style 契合度打分,同分取**先挂
// 的那个** —— 所以挂载顺序即优先级:正文字体在前,兜底往后排。
//
// 词典这边一链可能同时挂着「BMP 平面」「扩展 B 平面」「扩展 G 平面」几支内嵌
// 字体再加一支系统兜底字体,全靠这套逐码点挑选把扩展区汉字喂给对的那一支。

#include "BookFont.h"

#include <cstdint>

namespace dictapp {

namespace reader {

class FontChain : public freeink::book::BookFont {
public:
    bool add(freeink::book::RenderFont *font, uint8_t styleFlags = 0);
    void clear();

    uint8_t count() const { return count_; }
    freeink::book::RenderFont *at(uint8_t i) const {
        return i < count_ ? entries_[i].font : nullptr;
    }

    // — BookFont —
    int16_t advance(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) override;
    int16_t lineHeight(uint16_t sizePx) override;
    int16_t ascent(uint16_t sizePx) override;
    int16_t kerning(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) override;
    uint32_t ligature(uint32_t left, uint32_t right, uint8_t styleFlags) override;
    bool covers(uint32_t codepoint) override;

    // 画 codepoint 该用哪支 face。faceFlagsOut(可选)收下那支注册的 style,
    // 渲染器据此决定要不要合成粗体。
    freeink::book::RenderFont *fontFor(uint32_t codepoint, uint8_t styleFlags = 0,
                                       uint8_t *faceFlagsOut = nullptr);

private:
    struct Entry {
        freeink::book::RenderFont *font;
        uint8_t flags;
    };
    // 上游 FreeInkBook 是 8(一本书最多正文 + 粗 + 斜 + 几支兜底)。词典这边一条链上
    // 要挂好几支「按平面分工」的内嵌字体:万象指掌的 body 就占了 7 支,再留通用兜底和
    // 扩展区尾字体两格,8 不够。Entry 一个 16 字节,放宽到 10 每条链只多占 32 字节。
    static constexpr uint8_t kMaxFaces = 10;
    Entry entries_[kMaxFaces] = {};
    uint8_t count_ = 0;

    // 逐码点挑 face 的结果缓存(直接映射,冲突即替换)。排版量宽度和渲染落墨会对
    // 同一个字反复调 fontFor/advance,没有缓存时每次都要扫一遍整条链、逐支加锁查
    // cmap —— 一页字几千个,这一步能占到重画的很大一部分。
    struct FaceCacheEntry {
        uint32_t cp = 0;
        uint8_t style = 0;
        uint8_t valid = 0;
        uint8_t found = 0;  // 链上真有哪支认得这个码点(不是回退到第一支)
        uint8_t flags = 0;
        freeink::book::RenderFont *font = nullptr;
    };
    struct AdvCacheEntry {
        uint32_t cp = 0;
        uint16_t size = 0;
        uint8_t style = 0;
        uint8_t valid = 0;
        int16_t value = 0;
    };
    static constexpr uint32_t kCacheSlots = 1024;
    FaceCacheEntry face_cache_[kCacheSlots] = {};
    AdvCacheEntry adv_cache_[kCacheSlots] = {};

    void invalidate_caches();
    freeink::book::RenderFont *resolve_face(uint32_t cp, uint8_t style, uint8_t &flags,
                                            bool &found);
};

}  // namespace reader

}  // namespace dictapp
