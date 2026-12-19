#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dict/css_fontface.h"
#include "engine/font_chain.h"
#include "engine/free_type_font.h"

namespace dictapp {

namespace dict {

class MdxDict;

// 一部词典的全部字体:从 mdd 里掏出 @font-face 指向的 woff/woff2,建成 FreeType
// face,再按 CSS 的 font-family 链组织成 FontChain。
//
// 与 reader 的 ReaderFontSet 同构(那边源是 EPUB 的 ZIP),但源是 mdd,而且这里
// 要处理「一条链里按平面分工的多支字体」这件事 —— 万象指掌的 body 就挂着 BMP 平面、
// 扩展 B 平面、扩展 G 平面、私用区各一支,全靠 FontChain 逐码点挑。
//
// 生命周期:face 的字节归本对象所有(FreeType 只是借用),链里的指针都指向这些
// face,所以本对象活多久,链就能用多久。
class DictFontSet {
public:
    DictFontSet();
    ~DictFontSet();
    DictFontSet(const DictFontSet &) = delete;
    DictFontSet &operator=(const DictFontSet &) = delete;

    // 把每条规则指向的字体从 mdd 取出来建 face。url 是 CSS 里的相对路径,内部按
    // 「/ → \、去掉 ./ 或开头的 /、前面补 \」映射成 mdd 资源名。
    // fallback_path 是系统兜底字体(设备上是 ~/.fonts 里那支中文字体);给空串就
    // 没有兜底,链里一支都没有时 litehtml 那边会拿到空链。
    // extension_path 是**扩展区尾字体**(如 SPTICIHAI3.0-Medium-plane02,只有扩展 B–F、
    // 一个 BMP 汉字都没有),挂在链的最末。它盖的是兜底字体也没有的扩展平面;放在最后
    // 所以永远抢不到 BMP 码点。同样可给空串。
    // css_path 只用来算字体缓存的 key(见 font_cache.h)—— 取字节那一步是这几百毫秒
    // 到十秒的来源,缓存命中就能整段跳过。给空串就是不缓存。
    // 返回成功装载的支数;失败的支(资源没有、woff2 解不开)只记日志,不致命。
    size_t load(const MdxDict &mdd, const std::vector<FontFaceRule> &rules,
                const std::string &fallback_path,
                const std::string &extension_path = std::string(),
                const std::string &css_path = std::string());

    // family 逗号列表(就是 font_description::family 那个整串) → 对应的链。
    // 同一串列表重复问只建一次。返回的引用活到本对象析构。
    reader::FontChain &chain_for(const std::string &family_list);

    // 默认正文链(就是 body 那条最长的 family 列表)。某条 family 列表一支内嵌字体都
    // 匹配不上时(万象指掌的 CSS 里写着 sans-serif / Calibri / Heiti,还有笔误成
    // ZhongHuaSongPlane00 的),挂出来就只有兜底那一支 —— 常用字都会掉豆腐。这种情况下
    // 改用这条默认链。空串表示不做这个回退。
    void set_default_family(const std::string &family_list) { default_family_ = family_list; }

    size_t face_count() const { return faces_.size(); }
    // 字体字节合计 —— 这些是常驻内存(FreeType 借的是这块),内存预算看这个数。
    size_t bytes() const { return bytes_; }

private:
    struct Face {
        std::unique_ptr<freeink::book::RenderFont> font;
        std::vector<uint8_t> bytes;  // initMemory 只是借用;别动它的大小
        std::string family;
    };

    // family 名(lowercase) → 这个名下的 face,按 @font-face 出现顺序。一般一个
    // 名字一支;同名多支是按 unicode-range 分工切平面的,那就得按序全挂上。
    std::map<std::string, std::vector<Face *>> by_family_;

    std::vector<std::unique_ptr<Face>> faces_;  // 后面还有指针指着,别用 vector<Face>
    std::unique_ptr<Face> fallback_;
    std::unique_ptr<Face> extension_;
    std::map<std::string, std::unique_ptr<reader::FontChain>> chains_;
    std::string default_family_;
    size_t bytes_ = 0;
};

// 在 dirs 里逐支打开字体,挑第一支**真的覆盖汉字**的当兜底,找不到返回空串。
//
// 挑兜底字体不能按文件名抽签:这台机器 ~/.fonts 里唯一那支 MiSansL3vert-Regular.ttf
// 名字像正文字体,实际只有 8 个汉字(宝寶招财財进進),拿它兜底会让所有走不到内嵌字体
// 的常用字掉豆腐。所以逐支开 face,用 RenderFont::hasGlyph 验过再要。
//
// 还要**优先非粗体**:设备的 ~/.fonts 里 Go-Lava-NF-B.ttf(粗)按字典序排在
// Go-LavaPropo-NF-R.ttf(常规)前面,谁先验中谁就是兜底,不拦一下正文兜底就成了粗体。
// 判据是 FreeTypeFont::bold()(style_flags 或 OS/2 usWeightClass),不是文件名 ——
// 只有目录里全是粗体时才退而收粗体那支。
std::string find_fallback_font(const std::vector<std::string> &dirs);

// 在 dirs 里挑第一支**扩展区专用**字体当链尾,找不到返回空串。
//
// 判据是「有扩展 B(U+20000)、但没有 BMP 汉字(U+4E00)」—— 正好和 find_fallback_font
// 互补,不会把同一支挑两遍。SPTICIHAI3.0-Medium-plane02 这类内部名就是
// ZhongHuaSongPlane02 的字体就是这一档:4.3 万个扩展 B,一个 BMP 汉字都没有。
std::string find_extension_font(const std::vector<std::string> &dirs);

// 一次挑齐两支系统字体,并把结果按「字体目录清单 + 每支大小/修改时间」的指纹
// 缓存在 ~/.typix-dict/system_fonts。每次启动逐支 FT_New_Face 探测整个 ~/.fonts
// 很贵(设备上二十来支、两百多 MB),目录没变就直接用上次的。
struct SystemFonts {
    std::string fallback;
    std::string extension;
};
SystemFonts find_system_fonts(const std::vector<std::string> &dirs);

}  // namespace dict

}  // namespace dictapp
