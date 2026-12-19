#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "dict/css_fontface.h"

namespace dictapp {

namespace dict {

// 一部词典的内嵌字体字节的磁盘缓存。
//
// 为什么值得缓存:字体是**整块从 mdd 取**的 —— 先解压一个几百 KB 的记录块,再把
// upstream 交出来的 hex 串解码回字节。万象指掌那 12 支实测取字节要 8.9 秒,而
// FreeType 拿现成字节建 face 只要 1 秒。这笔钱每次开机都花一遍没有意义,因为解出来
// 的字节是完全确定的。
//
// key 由 mdd 和 css 的「路径 + 大小 + 修改时间」算出来(见 font_cache_key)—— 换
// 词典、改了 CSS、词典文件被替换,key 都跟着变,老目录自然作废(不主动删,同 key
// 再用得上)。
//
// 读写都是**整体**的:写先进临时目录、攒齐了再 rename 成正式目录(半份缓存比没有
// 更糟);读要清单逐条跟当前这批规则对得上才认。
//
// 缓存里存的是**已经过 repair_woff 的字节**,也就是原样喂给 FreeType 的那一份 ——
// 命中时连修补那一步都省了。
class FontCache {
public:
    explicit FontCache(const std::string &key);
    ~FontCache();
    FontCache(const FontCache &) = delete;
    FontCache &operator=(const FontCache &) = delete;

    // 缓存完整且条目数与规则数一致。为真才能指望 load_bytes 拿到东西。
    bool valid(const std::vector<FontFaceRule> &rules) const;

    // 第 idx 条规则的字节。只在 valid() 为真时调。
    bool load_bytes(size_t idx, std::vector<uint8_t> &out) const;

    // 懒加载用:某条规则在缓存里的 .bin 路径与大小(不存在给 false)。
    std::string entry_path(size_t idx) const;
    // 解压后的 sfnt 旁文件(可选;存在时懒加载直接 mmap 它)。
    std::string sfnt_path(size_t idx) const;
    bool entry_size(size_t idx, size_t &out) const;

    // 攒一份新的。对每条规则要么 put_bytes(取到字节了)要么 put_missing(资源不在
    // mdd 里、或建 face 失败)—— 逐条、按序调。commit() 之前什么都不落正式目录。
    void put_bytes(size_t idx, const std::vector<uint8_t> &bytes);
    void put_missing(size_t idx);
    // 全部攒齐才改名进正式目录。任何一步失败就整个放弃,下次再来。
    bool commit();

    const std::string &dir() const { return dir_; }

private:
    std::string dir_;
    std::string tmp_dir_;
    std::vector<std::string> lines_;
    bool writing_ = false;
    bool broken_ = false;
    bool committed_ = false;
};

// 缓存根目录:~/.typix-dict/fontcache。
std::string font_cache_root();

// mdd 与 css 的「路径 + 大小 + 修改时间」→ 一个目录名。内容一变,名字就变。
// css_path 可以给空串(词典没有 CSS)。
std::string font_cache_key(const std::string &mdd_path, const std::string &css_path);

// 原子地把解压后的 sfnt 写到 sfnt 路径(先写 .tmp 再 rename)。
bool write_font_cache_sfnt(const std::string &path, const void *data, size_t size);

}  // namespace dict

}  // namespace dictapp
