#include "dict/dict_canvas.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace dictapp {

namespace dict {

namespace {

// 一行的横向跨度,已按圆角内缩。
struct Span {
    int l, r;
};

// 左/右角在这一行造成的内缩量(左右对称,同一个算式)。只在角自己的那一段 y 区间
// 里算 —— 过了圆的中心再往后就该是 0,直接用 |dy| 会在下半段又冒出一个圆弧。
int corner_inset(int y, int y0, int h, int rx, int ry, bool top) {
    if(rx <= 0 || ry <= 0) return 0;
    const double cy = top ? (y0 + ry) : (y0 + h - ry);
    const double dy = top ? (cy - (y + 0.5)) : ((y + 0.5) - cy);
    if(dy <= 0 || dy >= ry) return 0;
    const double t = dy / ry;
    return (int)(rx * (1.0 - std::sqrt(1.0 - t * t)) + 0.5);
}

void round_span(const Radii &rd, int y0, int h, int y, Span &out) {
    out.l = std::max(corner_inset(y, y0, h, rd.tl_x, rd.tl_y, true),
                     corner_inset(y, y0, h, rd.bl_x, rd.bl_y, false));
    out.r = std::max(corner_inset(y, y0, h, rd.tr_x, rd.tr_y, true),
                     corner_inset(y, y0, h, rd.br_x, rd.br_y, false));
}

// 把 radii 收进矩形尺寸允许的范围(litehtml 已经按 width/height 收过一次,这里
// 再兜一次底,免得短矩形上 inner 半径算出负数)。
Radii clamp_radii(const Radii &rd, int w, int h) {
    Radii r = rd;
    const int half_w = std::max(0, w / 2);
    const int half_h = std::max(0, h / 2);
    int *xs[] = {&r.tl_x, &r.tr_x, &r.br_x, &r.bl_x};
    int *ys[] = {&r.tl_y, &r.tr_y, &r.br_y, &r.bl_y};
    for(int i = 0; i < 4; ++i) {
        *xs[i] = std::min(std::max(*xs[i], 0), half_w);
        *ys[i] = std::min(std::max(*ys[i], 0), half_h);
    }
    return r;
}

}  // namespace

void canvas_fill(const Canvas &c, Rgba color, const Clip &clip) {
    canvas_fill_rect(c, clip.x0, clip.y0, clip.x1 - clip.x0, clip.y1 - clip.y0, color, clip);
}

void canvas_fill_rect(const Canvas &c, int x, int y, int w, int h, Rgba color, const Clip &clip) {
    if(w <= 0 || h <= 0 || ((color >> 24) & 0xFF) == 0) return;
    const int x0 = std::max(x, clip.x0), x1 = std::min(x + w, clip.x1);
    const int y0 = std::max(y, clip.y0), y1 = std::min(y + h, clip.y1);
    if(x0 >= x1 || y0 >= y1) return;
    const bool opaque = ((color >> 24) & 0xFF) == 255;
    for(int yy = y0; yy < y1; ++yy) {
        uint8_t *dst = c.pixels + (size_t)yy * c.stride + (size_t)x0 * 4;
        if(opaque) {
            fill_span_opaque(dst, x1 - x0, color);
        } else {
            for(int xx = x0; xx < x1; ++xx, dst += 4) canvas_blend_px(dst, color, 255);
        }
    }
}

void canvas_fill_round(const Canvas &c, int x, int y, int w, int h, const Radii &radii_in,
                       Rgba color, const Clip &clip) {
    if(w <= 0 || h <= 0 || ((color >> 24) & 0xFF) == 0) return;
    const Radii rd = clamp_radii(radii_in, w, h);
    const bool opaque = ((color >> 24) & 0xFF) == 255;
    const int y0 = std::max(y, clip.y0), y1 = std::min(y + h, clip.y1);
    if(y0 >= y1) return;
    for(int yy = y0; yy < y1; ++yy) {
        Span s;
        round_span(rd, y, h, yy, s);
        const int l = std::max(x + s.l, clip.x0);
        const int r = std::min(x + w - s.r, clip.x1);
        if(l >= r) continue;
        uint8_t *dst = c.pixels + (size_t)yy * c.stride + (size_t)l * 4;
        if(opaque) {
            fill_span_opaque(dst, r - l, color);
        } else {
            for(int xx = l; xx < r; ++xx, dst += 4) canvas_blend_px(dst, color, 255);
        }
    }
}

void canvas_border(const Canvas &c, int x, int y, int w, int h, const BorderSides &b,
                   const Clip &clip) {
    const bool any = b.top.visible || b.right.visible || b.bottom.visible || b.left.visible;
    if(w <= 0 || h <= 0 || !any) return;
    const Radii outer_rd = clamp_radii(b.radii, w, h);
    // 内圈:外圈各边收进对应边框宽度,圆角半径同步收 —— 少了这步,1px 边框在圆角
    // 处会自己盖住自己,看着比别处粗。
    const int ix = x + std::max(0, b.left.width);
    const int iy = y + std::max(0, b.top.width);
    const int iw = w - std::max(0, b.left.width) - std::max(0, b.right.width);
    const int ih = h - std::max(0, b.top.width) - std::max(0, b.bottom.width);
    Radii inner_rd;
    inner_rd.tl_x = outer_rd.tl_x - std::max(0, b.left.width);
    inner_rd.tl_y = outer_rd.tl_y - std::max(0, b.top.width);
    inner_rd.tr_x = outer_rd.tr_x - std::max(0, b.right.width);
    inner_rd.tr_y = outer_rd.tr_y - std::max(0, b.top.width);
    inner_rd.br_x = outer_rd.br_x - std::max(0, b.right.width);
    inner_rd.br_y = outer_rd.br_y - std::max(0, b.bottom.width);
    inner_rd.bl_x = outer_rd.bl_x - std::max(0, b.left.width);
    inner_rd.bl_y = outer_rd.bl_y - std::max(0, b.bottom.width);
    if(iw <= 0 || ih <= 0) {  // 边框比盒子还宽,整块都是边框色
        canvas_fill_round(c, x, y, w, h, outer_rd, b.top.color, clip);
        return;
    }

    const int y0 = std::max(y, clip.y0), y1 = std::min(y + h, clip.y1);
    const int top_end = y + std::max(0, b.top.width);
    const int bottom_beg = y + h - std::max(0, b.bottom.width);
    auto draw_hspan = [&](int yy, int l, int r, Rgba col) {
        if(l >= r) return;
        uint8_t *dst = c.pixels + (size_t)yy * c.stride + (size_t)l * 4;
        if(((col >> 24) & 0xFF) == 255) {
            fill_span_opaque(dst, r - l, col);
        } else {
            for(int xx = l; xx < r; ++xx, dst += 4) canvas_blend_px(dst, col, 255);
        }
    };
    for(int yy = y0; yy < y1; ++yy) {
        Span o{}, in{};
        round_span(outer_rd, y, h, yy, o);
        round_span(inner_rd, iy, ih, yy, in);
        const int ol = x + o.l, orr = x + w - o.r;
        // 内圈在这一行可能整行都不存在(行落在圆角弧里)。那就把「左边一段」拉到整行,
        // 让这行整个按边框色走。
        int il = std::max(x + in.l, ix);
        int ir = std::min(x + w - in.r, ix + iw);
        if(il >= ir) il = ir = orr;

        const bool in_top = b.top.visible && yy < top_end;
        const bool in_bottom = b.bottom.visible && yy >= bottom_beg;
        if(in_top || in_bottom) {  // 上下边框整行铺满,拐角归它
            const Rgba col = in_top ? b.top.color : b.bottom.color;
            draw_hspan(yy, std::max(ol, clip.x0), std::min(orr, clip.x1), col);
            continue;
        }
        if(b.left.visible) draw_hspan(yy, std::max(ol, clip.x0), std::min(il, clip.x1), b.left.color);
        if(b.right.visible)
            draw_hspan(yy, std::max(ir, clip.x0), std::min(orr, clip.x1), b.right.color);
    }
}

void canvas_glyph(const Canvas &c, const uint8_t *cov, int w, int h, int x, int y, Rgba color,
                  const Clip &clip) {
    if(cov == nullptr || w <= 0 || h <= 0) return;
    const int x0 = std::max(x, clip.x0), x1 = std::min(x + w, clip.x1);
    const int y0 = std::max(y, clip.y0), y1 = std::min(y + h, clip.y1);
    if(x0 >= x1 || y0 >= y1) return;
    const uint32_t ca = (color >> 24) & 0xFF;
    const uint32_t cb = color & 0xFF, cg = (color >> 8) & 0xFF, cr = (color >> 16) & 0xFF;
    if(ca == 255) {
        // 最常见的一路:不透明墨色,覆盖率就是 alpha。省掉每像素算 alpha 的乘除。
        const uint32_t px = pack_px(color);
        for(int yy = y0; yy < y1; ++yy) {
            const uint8_t *src = cov + (size_t)(yy - y) * w + (x0 - x);
            uint8_t *dst = c.pixels + (size_t)yy * c.stride + (size_t)x0 * 4;
            for(int xx = x0; xx < x1; ++xx, ++src, dst += 4) {
                const uint32_t a = *src;
                if(a == 0) continue;
                if(a == 255) {
                    std::memcpy(dst, &px, sizeof(px));
                    continue;
                }
                const uint32_t inv = 255 - a;
                dst[0] = (uint8_t)div255_floor(dst[0] * inv + cb * a);
                dst[1] = (uint8_t)div255_floor(dst[1] * inv + cg * a);
                dst[2] = (uint8_t)div255_floor(dst[2] * inv + cr * a);
                dst[3] = (uint8_t)div255_floor(dst[3] * inv + 255 * a);
            }
        }
        return;
    }
    for(int yy = y0; yy < y1; ++yy) {
        const uint8_t *src = cov + (size_t)(yy - y) * w + (x0 - x);
        uint8_t *dst = c.pixels + (size_t)yy * c.stride + (size_t)x0 * 4;
        for(int xx = x0; xx < x1; ++xx, ++src, dst += 4) canvas_blend_px(dst, color, *src);
    }
}

void canvas_image(const Canvas &c, const uint32_t *src, int sw, int sh, int dx, int dy, int dw,
                  int dh, const Clip &clip, const Radii *round, const Clip *round_box) {
    if(src == nullptr || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    const int x0 = std::max(dx, clip.x0), x1 = std::min(dx + dw, clip.x1);
    const int y0 = std::max(dy, clip.y0), y1 = std::min(dy + dh, clip.y1);
    if(x0 >= x1 || y0 >= y1) return;

    // 圆角遮罩:每行把落点再收进圆角矩形在这一行的跨度里。贴图是一行一行来的,
    // 所以这里只是把 [x0,x1) 换成 [l,r),不用逐像素判。
    const Radii rd = round != nullptr ? clamp_radii(*round, round_box->x1 - round_box->x0,
                                                    round_box->y1 - round_box->y0)
                                      : Radii{};
    const bool masked = round != nullptr;

    // 源坐标按「目的像素中心对齐」映射,免得上采样时整体偏半格。
    struct Axis {
        int i0, i1;
        uint32_t f;  // 16.16 小数
    };
    std::vector<Axis> xs((size_t)(x1 - x0));
    for(int xx = x0; xx < x1; ++xx) {
        const double u = ((xx - dx) + 0.5) * (double)sw / dw - 0.5;
        int i0 = (int)std::floor(u);
        uint32_t f = (uint32_t)std::max(0.0, (u - i0)) * 65536u;
        int i1 = i0 + 1;
        i0 = std::min(std::max(i0, 0), sw - 1);
        i1 = std::min(std::max(i1, 0), sw - 1);
        xs[(size_t)(xx - x0)] = Axis{i0, i1, f};
    }
    for(int yy = y0; yy < y1; ++yy) {
        int row_x0 = x0, row_x1 = x1;
        if(masked) {
            Span s;
            round_span(rd, round_box->y0, round_box->y1 - round_box->y0, yy, s);
            row_x0 = std::max(row_x0, round_box->x0 + s.l);
            row_x1 = std::min(row_x1, round_box->x1 - s.r);
            if(row_x0 >= row_x1) continue;
        }
        const double v = ((yy - dy) + 0.5) * (double)sh / dh - 0.5;
        int j0 = (int)std::floor(v);
        const uint32_t g = (uint32_t)(std::max(0.0, (v - j0)) * 65536.0);
        int j1 = j0 + 1;
        j0 = std::min(std::max(j0, 0), sh - 1);
        j1 = std::min(std::max(j1, 0), sh - 1);
        const uint32_t* row0 = src + (size_t)j0 * sw;
        const uint32_t* row1 = src + (size_t)j1 * sw;
        uint8_t *dst = c.pixels + (size_t)yy * c.stride + (size_t)row_x0 * 4;
        for(int xx = row_x0; xx < row_x1; ++xx, dst += 4) {
            const Axis &ax = xs[(size_t)(xx - x0)];
            const uint32_t p00 = row0[ax.i0], p10 = row0[ax.i1];
            const uint32_t p01 = row1[ax.i0], p11 = row1[ax.i1];
            // 双线性在**预乘 alpha** 的空间里做:透明像素的 RGB 基本都是 0,按非预乘
            // 直接插值会把边缘往黑里拉(线图上一圈黑边)。所以 RGB 先各自乘上自己的
            // alpha 再加权,最后除回 alpha。权重是 16.16 的乘积,最高到 2^32,中间量
            // 一律 64 位 —— 32 位会在这两步上溢出,算出来的颜色恒为 0,图就是一片空白。
            const uint64_t w00 = (uint64_t)(65536u - ax.f) * (65536u - g);
            const uint64_t w10 = (uint64_t)ax.f * (65536u - g);
            const uint64_t w01 = (uint64_t)(65536u - ax.f) * g;
            const uint64_t w11 = (uint64_t)ax.f * g;
            const uint64_t a00 = (p00 >> 24) & 0xFF, a10 = (p10 >> 24) & 0xFF;
            const uint64_t a01 = (p01 >> 24) & 0xFF, a11 = (p11 >> 24) & 0xFF;
            const uint64_t asum = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;  // alpha × 2^32
            if(asum == 0) continue;
            const uint32_t a = (uint32_t)(asum >> 32);
            if(a == 0) continue;
            uint32_t out = a << 24;
            for(int sh_i = 16; sh_i >= 0; sh_i -= 8) {
                const uint64_t c00 = (p00 >> sh_i) & 0xFF, c10 = (p10 >> sh_i) & 0xFF;
                const uint64_t c01 = (p01 >> sh_i) & 0xFF, c11 = (p11 >> sh_i) & 0xFF;
                const uint64_t csum = c00 * a00 * w00 + c10 * a10 * w10 + c01 * a01 * w01 +
                                      c11 * a11 * w11;  // 通道 × alpha × 2^32
                out |= (uint32_t)(csum / asum) << sh_i;
            }
            canvas_blend_px(dst, out, 255);
        }
    }
}

}  // namespace dict

}  // namespace dictapp
