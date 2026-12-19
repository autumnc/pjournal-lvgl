#include "engine/font_chain.h"

namespace dictapp {

namespace reader {

using freeink::book::RenderFont;
using freeink::book::StyleBold;
using freeink::book::StyleItalic;
using freeink::book::StyleNone;

namespace {
constexpr uint8_t kStyleMask = StyleBold | StyleItalic;
}

bool FontChain::add(RenderFont *font, uint8_t styleFlags) {
    if(font == nullptr || count_ >= kMaxFaces) return false;
    entries_[count_].font = font;
    entries_[count_].flags = static_cast<uint8_t>(styleFlags & kStyleMask);
    ++count_;
    invalidate_caches();
    return true;
}

void FontChain::invalidate_caches() {
    for(uint32_t i = 0; i < kCacheSlots; ++i) {
        face_cache_[i].valid = 0;
        adv_cache_[i].valid = 0;
    }
}

void FontChain::clear() {
    for(uint8_t i = 0; i < count_; ++i) entries_[i] = Entry{};
    count_ = 0;
    invalidate_caches();
}

RenderFont *FontChain::resolve_face(uint32_t codepoint, uint8_t styleFlags, uint8_t &flags,
                                    bool &found) {
    const uint8_t want = static_cast<uint8_t>(styleFlags & kStyleMask);
    const uint32_t slot = ((codepoint * 2654435761u) ^ (want * 40503u)) & (kCacheSlots - 1);
    FaceCacheEntry &cached = face_cache_[slot];
    if(cached.valid && cached.cp == codepoint && cached.style == want) {
        flags = cached.flags;
        found = cached.found != 0;
        return cached.font;
    }

    RenderFont *best = nullptr;
    uint8_t bestFlags = 0;
    int bestScore = -1;
    // 这条链上能拿到的最高分。同分取先挂的,所以一旦碰到最高分就能停 —— 这条
    // 提前退出也是懒加载字体的前提:不能为了量一个常用字把所有 face 都碰醒。
    int maxScore = 0;
    for(uint8_t i = 0; i < count_; ++i) {
        const uint8_t have = entries_[i].flags;
        int score;
        if(have == want) score = 3;
        else if(have != 0 && (have & want) == have) score = 2;
        else if(have == 0) score = 1;
        else score = 0;
        if(score > maxScore) maxScore = score;
    }
    for(uint8_t i = 0; i < count_; ++i) {
        if(!entries_[i].font->hasGlyph(codepoint)) continue;
        const uint8_t have = entries_[i].flags;
        int score;
        if(have == want) score = 3;                              // 样式正对
        else if(have != 0 && (have & want) == have) score = 2;   // 是所要求样式的子集
        else if(have == 0) score = 1;                            // 退到常规
        else score = 0;                                          // 字形有、样式不对
        if(score > bestScore) {
            bestScore = score;
            best = entries_[i].font;
            bestFlags = have;
        }
        if(bestScore == maxScore) break;
    }
    found = best != nullptr;
    // 一支都不认这个码点时退回第一支:让它画 .notdef(豆腐),总好过什么都不画。
    // 「有没有缺字」由 covers() 严格回答,调用方按那个提示。
    if(best == nullptr && count_ > 0) {
        best = entries_[0].font;
        bestFlags = entries_[0].flags;
    }
    cached.cp = codepoint;
    cached.style = want;
    cached.valid = 1;
    cached.found = found ? 1 : 0;
    cached.flags = bestFlags;
    cached.font = best;
    flags = bestFlags;
    return best;
}

RenderFont *FontChain::fontFor(uint32_t codepoint, uint8_t styleFlags, uint8_t *faceFlagsOut) {
    uint8_t flags = 0;
    bool found = false;
    RenderFont *face = resolve_face(codepoint, styleFlags, flags, found);
    if(faceFlagsOut != nullptr) *faceFlagsOut = flags;
    return face;
}

int16_t FontChain::advance(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) {
    const uint8_t style = static_cast<uint8_t>(styleFlags & kStyleMask);
    const uint32_t slot =
        ((codepoint * 2654435761u) ^ (sizePx * 40503u) ^ (style * 2246822519u)) &
        (kCacheSlots - 1);
    AdvCacheEntry &cached = adv_cache_[slot];
    if(cached.valid && cached.cp == codepoint && cached.size == sizePx && cached.style == style)
        return cached.value;

    uint8_t flags = 0;
    bool found = false;
    RenderFont *font = resolve_face(codepoint, style, flags, found);
    const int16_t value = font != nullptr ? font->advance(codepoint, sizePx, style) : 0;
    cached.cp = codepoint;
    cached.size = sizePx;
    cached.style = style;
    cached.valid = 1;
    cached.value = value;
    return value;
}

int16_t FontChain::lineHeight(uint16_t sizePx) {
    return count_ > 0 ? entries_[0].font->lineHeight(sizePx) : static_cast<int16_t>(sizePx);
}

int16_t FontChain::ascent(uint16_t sizePx) {
    return count_ > 0 ? entries_[0].font->ascent(sizePx) : static_cast<int16_t>(sizePx);
}

uint32_t FontChain::ligature(uint32_t left, uint32_t right, uint8_t styleFlags) {
    RenderFont *a = fontFor(left, styleFlags);
    RenderFont *b = fontFor(right, styleFlags);
    if(a == nullptr || a != b) return 0;
    const uint32_t lig = a->ligature(left, right, styleFlags);
    // 连字字形必须来自同一支 face,否则前后两次量的宽度对不上。
    return lig != 0 && fontFor(lig, styleFlags) == a ? lig : 0;
}

bool FontChain::covers(uint32_t codepoint) {
    // fontFor() 会退回第一支,covers 问的却是严格问题。resolve_face 里的 found 就是
    // 「链上真有哪支认得它」,缓存命中后不用再逐支加锁探 hasGlyph。
    uint8_t flags = 0;
    bool found = false;
    resolve_face(codepoint, 0, flags, found);
    return found;
}

int16_t FontChain::kerning(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) {
    RenderFont *a = fontFor(left, styleFlags);
    RenderFont *b = fontFor(right, styleFlags);
    if(a == nullptr || a != b) return 0;
    return a->kerning(left, right, sizePx, styleFlags);
}

}  // namespace reader

}  // namespace dictapp
