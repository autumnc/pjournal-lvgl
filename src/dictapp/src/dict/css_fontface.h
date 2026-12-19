#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dictapp {

namespace dict {

// CSS 里的一条 @font-face。
//
// litehtml 完全不认 @font-face —— 全树 grep 无命中。内嵌字体得我们自己从 mdd 里掏
// 出来喂 FreeType,所以下发给 litehtml 之前必须把这些块从 CSS 文本里剥掉(留着它
// 也不报错,就是白占字节,而且 <link> 的 CSS 文本是我们自己灌进去的,越短越好)。
struct FontFaceRule {
    std::string family;               // font-family 的值,已去引号
    std::string url;                  // src 里第一个 url() 的值,原样(还没映射成 mdd 资源名)
    uint32_t range_lo = 0;            // unicode-range 的并集下界(仅作提示,不当硬过滤)
    uint32_t range_hi = 0x10FFFF;     // 并集上界
    bool has_range = false;           // 没写 unicode-range 就是覆盖全部
};

// 抽出全部 @font-face,并**就地**把它们从 css 里抹掉。返回的规则顺序即 CSS 里的顺序。
std::vector<FontFaceRule> extract_font_faces(std::string &css);

// 补上漏掉的 '}',返回补的个数(0 表示括号本来就是平的)。
//
// CSS 里少一个 '}' 是会**传染**的:后面所有内容都被吞进那个没关上的块。litehtml 只
// 支持「@media/@supports 里放样式规则」这一层嵌套,所以「已经在一个样式规则里又碰到
// '{'」必然是作者漏了 '}' —— 万象指掌 Style0001.css:487 的 `div[y] {display:inline;`
// 就是这毛病:它让 485 行的 @media(pointer:coarse) 一路吞到文件尾,连带丢掉
// `img{max-width:100%}` 等约 190 行(字源那张图因此按原始 2085px 画出来、被裁掉一半)。
//
// 只在确实矛盾处动手,字符串和注释里的 '{' 都跳过;合法 CSS 走不进这个分支。
size_t repair_css_braces(std::string &css);

// 挑出 CSS 里最长的那条 font-family 值,当正文的默认字体链。
//
// litehtml 的 font_description::family 保留整串逗号列表,所以平时不用猜「正文用哪条
// 链」—— 它有 font-family 就照抄。只有元素一个 font-family 都没有(font-description
// 为空)时才轮到这条兜底,那时得给 litehtml 一个默认名。
//
// 判据是「逗号最多」:万象指掌的 body 挂 8 个名字,其余规则最多两三个,所以最长的
// 那条就是正文那条。掐掉首尾空白、内部换行折成空格,引号留着(链那边自己剥)。
std::string widest_family_list(const std::string &css);

}  // namespace dict

}  // namespace dictapp
