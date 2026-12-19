#pragma once

#include <cstdint>
#include <cstring>

// 一块 32 位画布 + 几个混合原语。词条正文最后就落在这么一块内存上,再由上层整体
// 交给 LVGL 显示 —— LVGL 只当「把这块内存推到屏幕」的角色,排版和栅格化全在这里,
// 于是主机上不开图形界面就能把一页画出来看(P2 的验证测试就是这么干的)。
//
// 字节序:每像素 4 字节,内存里按 B,G,R,A 排 —— 正是 LVGL 9 的
// LV_COLOR_FORMAT_ARGB8888(lv_color32_t 的字段声明顺序)。颜色参数一律用
// 0xAARRGGBB 这种独立于字节序的写法。几何计算照 reader 的 page_canvas 那套走。

namespace dictapp {

namespace dict {

using Rgba = uint32_t;  // 0xAARRGGBB

constexpr Rgba rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return ((Rgba)a << 24) | ((Rgba)r << 16) | ((Rgba)g << 8) | (Rgba)b;
}

struct Canvas {
    uint8_t *pixels = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;  // 每行字节数
};

// 裁剪矩形,半开区间 [x0,x1) × [y0,y1)。litehtml 的 clip 栈和画布边界求交后就是它。
struct Clip {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

inline Clip clip_intersect(const Clip &a, const Clip &b) {
    Clip c;
    c.x0 = a.x0 > b.x0 ? a.x0 : b.x0;
    c.y0 = a.y0 > b.y0 ? a.y0 : b.y0;
    c.x1 = a.x1 < b.x1 ? a.x1 : b.x1;
    c.y1 = a.y1 < b.y1 ? a.y1 : b.y1;
    if(c.x1 < c.x0) c.x1 = c.x0;
    if(c.y1 < c.y0) c.y1 = c.y0;
    return c;
}

inline Clip clip_viewport(const Canvas &c) {
    return Clip{0, 0, c.width, c.height};
}

// 圆角矩形的四个角。椭圆角:每个角给 x/y 两个半径(litehtml 的 border_radiuses
// 就是这么表达的)。0 就是直角。
struct Radii {
    int tl_x = 0, tl_y = 0;
    int tr_x = 0, tr_y = 0;
    int br_x = 0, br_y = 0;
    int bl_x = 0, bl_y = 0;
};

struct BorderSide {
    int width = 0;
    Rgba color = 0;
    bool visible = false;
};

struct BorderSides {
    BorderSide top, right, bottom, left;
    Radii radii;
};

// 255 整除的定点近似(x 最大 65025,结果与 x/255 完全一致)。
inline uint32_t div255_floor(uint32_t x) { return (x + 1 + (x >> 8)) >> 8; }
inline uint32_t div255_round(uint32_t x) { return (x + 128 + ((x + 128) >> 8)) >> 8; }

// 0xAARRGGBB 按 B,G,R,A 字节序写进内存时对应的 32 位整数。小端机上就是 color
// 本身,memcpy 让编译器按字节序消掉这层转换。
inline uint32_t pack_px(Rgba color) {
    const uint8_t bytes[4] = {(uint8_t)(color & 0xFF), (uint8_t)((color >> 8) & 0xFF),
                              (uint8_t)((color >> 16) & 0xFF), (uint8_t)(color >> 24)};
    uint32_t out = 0;
    std::memcpy(&out, bytes, sizeof(out));
    return out;
}

// 把一个颜色按覆盖率混进一个像素(dst 是 B,G,R,A 四字节)。color 的 alpha 一并算进
// 去 —— 半透明的底色(opacity / rgba())也是这么来的。渐变那种逐像素算色的场合要
// 自己拿走它,别的原语都盖不到。
inline void canvas_blend_px(uint8_t *dst, Rgba color, uint32_t cov) {
    if(cov == 0) return;
    const uint32_t ca = (color >> 24) & 0xFF;
    const uint32_t a = div255_round(ca * cov);
    if(a == 0) return;
    if(a == 255) {
        const uint32_t px = pack_px(color);
        std::memcpy(dst, &px, sizeof(px));
        return;
    }
    const uint32_t inv = 255 - a;
    dst[0] = (uint8_t)div255_floor(dst[0] * inv + (color & 0xFF) * a);
    dst[1] = (uint8_t)div255_floor(dst[1] * inv + ((color >> 8) & 0xFF) * a);
    dst[2] = (uint8_t)div255_floor(dst[2] * inv + ((color >> 16) & 0xFF) * a);
    dst[3] = (uint8_t)div255_floor(dst[3] * inv + 255 * a);
}

// 整行铺一个不透明颜色(32 位写;同色字节时退成 memset)。
inline void fill_span_opaque(uint8_t *dst, int count, Rgba color) {
    if(count <= 0) return;
    const uint32_t px = pack_px(color);
    const uint32_t b = px & 0xFF;
    if(((px >> 8) & 0xFF) == b && ((px >> 16) & 0xFF) == b && ((px >> 24) & 0xFF) == b) {
        std::memset(dst, (int)b, (size_t)count * 4);
        return;
    }
    uint32_t *p = reinterpret_cast<uint32_t *>(dst);
    for(int i = 0; i < count; ++i) p[i] = px;
}

// 视口里铺一块底色(整屏清屏用)。
void canvas_fill(const Canvas &c, Rgba color, const Clip &clip);

void canvas_fill_rect(const Canvas &c, int x, int y, int w, int h, Rgba color, const Clip &clip);

// 圆角矩形填充。radii 全 0 时和 canvas_fill_rect 等价。
void canvas_fill_round(const Canvas &c, int x, int y, int w, int h, const Radii &radii, Rgba color,
                       const Clip &clip);

// 边框。只画那圈环,不动内部像素 —— 元素没有背景色时也不会把正文糊掉。
void canvas_border(const Canvas &c, int x, int y, int w, int h, const BorderSides &b,
                   const Clip &clip);

// 一个字:cov 是 w*h 的 8 位覆盖率位图,左上角落在 (x, y)。颜色带 alpha 一起混。
void canvas_glyph(const Canvas &c, const uint8_t *cov, int w, int h, int x, int y, Rgba color,
                  const Clip &clip);

// 图像缩放贴图。src 是 0xAARRGGBB 的紧排数组,双线性缩放到 (dx,dy,dw,dh) 再做 alpha 混合。
// 词典里的图不少是「小图拉大」(手写字头、波纹),最近邻会糊成马赛克。
//
// round 非空时,落点还额外被 round_box 那个圆角矩形约束 —— background-image 配上
// border-radius 的情形(CSS 里的 `a[nav]::before` 就同时有这两样)。传 nullptr 就是
// 纯矩形贴。
void canvas_image(const Canvas &c, const uint32_t *src, int sw, int sh, int dx, int dy, int dw,
                  int dh, const Clip &clip, const Radii *round = nullptr,
                  const Clip *round_box = nullptr);

}  // namespace dict

}  // namespace dictapp
