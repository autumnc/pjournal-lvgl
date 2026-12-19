#pragma once

#include <memory>
#include <string>
#include <vector>

namespace mdict {
class Mdict;
}

namespace dictapp {

namespace dict {

// header XML 里我们认的那几个属性。自取自用 —— mdict-cpp 的 encoding 是 private,
// 而且它读 header 时有几处对不上(见 .cpp 里的说明),不如自己读一遍。
struct MdxHeader {
    std::string encoding;        // Encoding=,原样字符串(UTF-8 / GBK / Big5 …)
    std::string engine_version;  // GeneratedByEngineVersion=
    bool encrypted = false;      // Encrypted= 不是 No
    bool strip_key = false;      // Stripkey=
    bool case_sensitive = true;  // KeyCaseSensitive=
};

// 一部 mdx(或 mdd)的解析句柄。
//
// mdict-cpp 只做「按 key 取字节」这一件事,而且有几处做得不对:编码不转换、
// 尾部 NUL 一律削光(二进制资源会被削坏)、记录块每次重解、@@@LINK 不管。这里
// 把这几件事补齐 —— 下游(界面、字体、图片)只认这个类,不直接碰 mdict-cpp。
class MdxDict {
public:
    MdxDict();
    ~MdxDict();
    MdxDict(const MdxDict &) = delete;
    MdxDict &operator=(const MdxDict &) = delete;

    // 打开并建索引。init() 会把整份 key 列表解出来(大词典几十 MB、几秒),
    // 记录块仍是惰性的。失败给 false,原因在 error()。
    bool open(const std::string &path);
    bool is_open() const { return doc_ != nullptr; }

    const std::string &path() const { return path_; }
    const std::string &error() const { return error_; }
    const MdxHeader &header() const { return header_; }

    // key 列表长度。MDX 是词条数,MDD 是资源数。
    size_t entry_count() const { return entries_.size(); }
    // 第 i 个 key(i 按字节序,不是文件顺序)。给前缀搜索和「随便看几条」用。
    const std::string &key_at(size_t i) const { return *entries_[i].key; }

    // 精确查词。def 是词条正文(UTF-8),@@@LINK= 已经跟到底。
    bool lookup(const std::string &key, std::string &def) const;

    // 以 p 开头的词,最多 limit 条,按字节序。
    std::vector<std::string> prefix(const std::string &p, size_t limit) const;

    // 资源(MDD)的原始字节,**原样**给出来 —— 一个字节都不动。图片和字体的末尾
    // 经常就是 0x00(woff 头里的 length 字段声明了确切长度,少一字节 FreeType 直接
    // 拒收),upstream 那种「把所有尾部 NUL 都削掉」会把资源削坏。
    bool resource(const std::string &name, std::string &raw) const;

    // 解压过几个记录块(命中缓存不涨)。给「缓存有没有生效」当证据。
    size_t block_decodes() const { return block_decodes_; }

    // 上一次 lookup 跟了几跳 @@@LINK(0 = 不是转发条目)。诊断用。
    int last_link_hops() const { return last_link_hops_; }

    // 上一次 lookup 失败的原因。空 = 就是查不到,不是坏了。
    //
    // 「查不到」和「读不出来」对用户是两件事:前者该提示换个词,后者说明这部词典
    // 我们啃不动(最常见的是记录块用 LZO 压的 —— mdict-cpp 只实现了 zlib)。
    const std::string &last_lookup_error() const { return lookup_error_; }

private:
    // 一条 key 在排序表里的位置。key 指向 mdict-cpp 那份字符串(它活到 doc_ 死),
    // 只有需要转码时(GBK 词典)才指向 owned_keys_ 里我们自己的那份 —— 918k 条的
    // 词典上,「每条存一份 std::string」比「存一个指针」多花 30 多 MB,不值得。
    struct Entry {
        const std::string *key;
        unsigned long record_start;
    };

    // 一条 key 的原始字节。MDD 走 hex 那条路(见 .cpp),别的直取。
    bool raw_value(const Entry &e, std::string &out) const;

    const Entry *find_exact(const std::string &key) const;

    std::unique_ptr<mdict::Mdict> doc_;
    std::string path_;
    std::string error_;
    MdxHeader header_;
    bool is_mdd_ = false;
    std::vector<std::string> owned_keys_;  // 只有转码过的键才放这儿
    std::vector<Entry> entries_;           // 按 key 的字节序排好

    // 记录块缓存:一次查词要解开一整个块(几百 KB),连着查相邻几条都会命中同一个。
    // mutable 是因为查词本身是 const 的 —— 下游(字体/图片/正文)拿到的都是
    // const MdxDict &,而「解过的块留在手上」只是实现细节,不是词典的状态。
    mutable long cached_rid_ = -1;
    mutable std::vector<std::pair<std::string, std::string>> cached_pairs_;
    mutable size_t block_decodes_ = 0;
    mutable int last_link_hops_ = 0;
    mutable std::string lookup_error_;
};

}  // namespace dict

}  // namespace dictapp
