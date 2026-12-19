#include "dict/mdx_dict.h"

#include "mdict.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iconv.h>

namespace dictapp {

namespace dict {

namespace {

// @@@LINK= 的跟链上限。真词典里最多两三层,给到 8 是防 A→B→A 这种环。
constexpr int kMaxLinkHops = 8;

// header XML 里的一个属性值。名字不区分大小写地找 "Name=\"" 再取到下一个引号。
std::string xml_attr(const std::string &xml, const std::string &name) {
    const std::string pat = name + "=\"";
    size_t at = xml.find(pat);
    if(at == std::string::npos) return std::string();
    at += pat.size();
    const size_t end = xml.find('"', at);
    if(end == std::string::npos) return std::string();
    return xml.substr(at, end - at);
}

// iconv 转 UTF-8。转不动给 false —— 宁可整条跳过,也不要吐半条乱码出去。
bool convert_to_utf8(const std::string &in, const char *from, std::string &out) {
    if(in.empty()) {
        out.clear();
        return true;
    }
    iconv_t cd = iconv_open("UTF-8", from);
    if(cd == (iconv_t)-1) return false;

    std::string result;
    result.resize(in.size() * 4 + 16);
    char *in_ptr = const_cast<char *>(in.data());
    size_t in_left = in.size();
    size_t total = 0;
    while(in_left > 0) {
        if(total + 16 > result.size()) result.resize(result.size() * 2);
        char *out_ptr = &result[total];
        size_t out_left = result.size() - total;
        const size_t rc = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
        total = result.size() - out_left;
        if(rc == (size_t)-1) {
            if(errno == E2BIG) continue;
            iconv_close(cd);
            return false;
        }
    }
    iconv_close(cd);
    result.resize(total);
    out = std::move(result);
    return true;
}

// 记录末尾那一个 '\0'。整个记录是 "\0" 结尾的,不属于内容 —— 但只能削这一个,
// 多削一个字节图片就坏了。
void strip_one_nul(std::string &s) {
    if(!s.empty() && s.back() == '\0') s.pop_back();
}

int hex_digit(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// upsteam 拿 hex 字符串当 mdd 的「值」交出来(见 be_bin_to_utf16),这里解回去。
// 末尾可能挂着一个不是十六进制字符的 '\0',遇到就停。
bool hex_decode(const std::string &hex, std::string &out) {
    out.clear();
    out.reserve(hex.size() / 2);
    for(size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = hex_digit(hex[i]);
        const int lo = hex_digit(hex[i + 1]);
        if(hi < 0 || lo < 0) break;
        out.push_back((char)((hi << 4) | lo));
    }
    return !out.empty();
}

// 一条词条是不是转发。形如 "@@@LINK=目标词",后面可能跟换行。
bool link_target(const std::string &def, std::string &target) {
    constexpr const char kMark[] = "@@@LINK=";
    if(def.compare(0, sizeof(kMark) - 1, kMark) != 0) return false;
    size_t at = sizeof(kMark) - 1;
    size_t end = def.size();
    while(end > at && (def[end - 1] == '\n' || def[end - 1] == '\r' || def[end - 1] == ' '))
        --end;
    if(end <= at) return false;
    target = def.substr(at, end - at);
    return true;
}

// header: [0:4] 大端长度 + UTF-16LE 的 XML。size 与 checksum 这里不看 ——
// 结构不对时 init() 自己会炸,我们只缺 Encoding 这类属性。
bool read_header_xml(const std::string &path, std::string &xml, std::string &err) {
    std::ifstream in(path, std::ios::binary);
    if(!in) {
        err = "打不开 " + path;
        return false;
    }
    unsigned char size_bytes[4] = {0, 0, 0, 0};
    in.read((char *)size_bytes, 4);
    if(in.gcount() != 4) {
        err = "文件太短,读不出 header 长度";
        return false;
    }
    const uint32_t size = ((uint32_t)size_bytes[0] << 24) | ((uint32_t)size_bytes[1] << 16) |
                          ((uint32_t)size_bytes[2] << 8) | (uint32_t)size_bytes[3];
    if(size == 0 || size > 16 * 1024 * 1024) {
        err = "header 长度不合理:" + std::to_string(size);
        return false;
    }
    std::string raw;
    raw.resize(size);
    in.read(&raw[0], size);
    if((size_t)in.gcount() != size) {
        err = "header 读不齐";
        return false;
    }
    if(!convert_to_utf8(raw, "UTF-16LE", xml)) {
        err = "header 不是 UTF-16LE";
        return false;
    }
    return true;
}

// mdict-cpp 解记录块时是直接 throw 的,消息是英文且面向开发者。翻成人话 —— 这些
// 不是「查不到」,是「这部词典我们啃不动」,用户该看到的差别就在这儿。
std::string friendly_decode_error(const std::string &what) {
    if(what.find("lzo") != std::string::npos || what.find("LZO") != std::string::npos)
        return "这一段正文是 LZO 压缩的,暂时读不出来";
    if(what.find("encrypt") != std::string::npos) return "词条正文被加密了,读不出来";
    if(what.find("uncompress block not support") != std::string::npos)
        return "这一段正文没有压缩,暂不支持这种写法";
    if(what.find("compress type") != std::string::npos)
        return "认不出这一段正文的压缩方式";
    if(what.find("decompress") != std::string::npos)
        return "这一段正文解压失败,词典文件可能坏了";
    return "读不出这一条正文:" + what;
}

}  // namespace

MdxDict::MdxDict() = default;
MdxDict::~MdxDict() = default;

bool MdxDict::open(const std::string &path) {
    doc_.reset();
    entries_.clear();
    owned_keys_.clear();
    cached_rid_ = -1;
    cached_pairs_.clear();
    error_.clear();
    path_ = path;
    is_mdd_ = path.size() >= 4 && path.compare(path.size() - 4, 4, ".mdd") == 0;

    std::string xml;
    if(!read_header_xml(path, xml, error_)) return false;
    header_.encoding = xml_attr(xml, "Encoding");
    header_.engine_version = xml_attr(xml, "GeneratedByEngineVersion");
    const std::string enc = xml_attr(xml, "Encrypted");
    header_.encrypted = !enc.empty() && enc != "No";
    header_.strip_key = xml_attr(xml, "Stripkey") == "Yes";
    header_.case_sensitive = xml_attr(xml, "KeyCaseSensitive") != "No";
    if(header_.encrypted) {
        error_ = "词典加密了(Encrypted=" + enc + "),暂不支持";
        return false;
    }

    auto doc = std::make_unique<mdict::Mdict>(path);
    try {
        doc->init();
    } catch(std::exception &e) {
        error_ = std::string("解析失败:") + e.what();
        return false;
    }

    // 键一律转成 UTF-8 再排序。mdict-cpp 的 be_bin_to_utf8 是原样拷贝,GBK 词典
    // 出来的就是 GBK 字节 —— 那种「排好的序」是 GBK 的序,拿 UTF-8 去二分是错的。
    // MDD 的键 mdict-cpp 已经按 UTF-16LE→UTF-8 转过了,这里不能再转一次。
    const bool need_convert =
        !is_mdd_ && !header_.encoding.empty() && header_.encoding != "UTF-8" &&
        header_.encoding != "utf-8" && header_.encoding != "UTF-16" &&
        header_.encoding != "utf-16";
    // owned_keys_ 里的元素地址被 entries_ 指着,先留够 —— 中途扩容会把它们全搬走。
    if(need_convert) owned_keys_.reserve(doc->keyList().size());
    for(const mdict::key_list_item *item : doc->keyList()) {
        Entry e;
        e.record_start = item->record_start;
        if(need_convert) {
            std::string converted;
            if(!convert_to_utf8(item->key_word, header_.encoding.c_str(), converted)) continue;
            owned_keys_.push_back(std::move(converted));
            e.key = &owned_keys_.back();
        } else {
            e.key = &item->key_word;
        }
        entries_.push_back(e);
    }
    // UTF-8 的原生键列表一般本来就是排好序的:先 O(n) 检查一遍,已有序就不做
    // O(n log n) 的 stable_sort(大词典打开时能省下不少时间和一份临时数组)。
    const auto key_less = [](const Entry &a, const Entry &b) { return *a.key < *b.key; };
    if(!std::is_sorted(entries_.begin(), entries_.end(), key_less))
        std::stable_sort(entries_.begin(), entries_.end(), key_less);

    doc_ = std::move(doc);
    return true;
}

const MdxDict::Entry *MdxDict::find_exact(const std::string &key) const {
    auto it = std::lower_bound(
        entries_.begin(), entries_.end(), key,
        [](const Entry &e, const std::string &v) { return *e.key < v; });
    if(it == entries_.end() || *it->key != key) return nullptr;
    return &*it;
}

bool MdxDict::raw_value(const Entry &e, std::string &out) const {
    // 解块会 throw(LZO、加密、坏文件…)。这里必须接住 —— 它一路穿到界面线程之外
    // 就是 std::terminate,整台机器的词典就退出去了。
    long rid = -1;
    try {
        rid = doc_->reduce_record_block_offset(e.record_start);
    } catch(std::exception &ex) {
        lookup_error_ = friendly_decode_error(ex.what());
        return false;
    }
    if(rid < 0) return false;
    if(rid != cached_rid_) {
        try {
            cached_pairs_ = doc_->decode_record_block_by_rid((unsigned long)rid);
        } catch(std::exception &ex) {
            lookup_error_ = friendly_decode_error(ex.what());
            cached_rid_ = -1;
            cached_pairs_.clear();
            return false;
        }
        cached_rid_ = rid;
        ++block_decodes_;
    }
    for(const std::pair<std::string, std::string> &p : cached_pairs_) {
        if(p.first != *e.key) continue;
        if(is_mdd_) {
            // mdd 的值 upstream 是当 hex 字符串交出来的(见 hex_decode 的说明)。
            // 解出来的**就是资源文件原样**,一个字节都不能再动 —— woff 的最后一字节
            // 常常正是 0x00(文件头 length 字段声明了确切长度,少一个字节 FreeType
            // 直接拒收,整片扩展平面就全掉豆腐)。hex 串尾那个非十六进制的 '\0' 由
            // hex_decode 自己剥。
            return hex_decode(p.second, out);
        }
        out = p.second;
        strip_one_nul(out);
        return true;
    }
    return false;
}

bool MdxDict::lookup(const std::string &key, std::string &def) const {
    last_link_hops_ = 0;
    lookup_error_.clear();
    if(!doc_ || is_mdd_) return false;

    std::string cur = key;
    for(int hop = 0; hop < kMaxLinkHops; ++hop) {
        const Entry *e = find_exact(cur);
        if(!e) return false;
        std::string raw;
        if(!raw_value(*e, raw)) return false;
        std::string target;
        if(!link_target(raw, target) || target == cur) {
            def = std::move(raw);
            last_link_hops_ = hop;
            return true;
        }
        cur = std::move(target);
    }
    // 走到这儿说明跟着 @@@LINK 转了八圈还没落地 —— 词典里的转发成环了。这跟「没有
    // 这个词」不是一回事:词是有的,是它自己的转发链坏了,得说清楚。
    lookup_error_ = "词条转发成了环,追不到正文";
    return false;
}

std::vector<std::string> MdxDict::prefix(const std::string &p, size_t limit) const {
    std::vector<std::string> out;
    if(!doc_ || p.empty()) return out;
    auto it = std::lower_bound(
        entries_.begin(), entries_.end(), p,
        [](const Entry &e, const std::string &v) { return *e.key < v; });
    for(; it != entries_.end() && out.size() < limit; ++it) {
        if(it->key->compare(0, p.size(), p) != 0) break;
        out.push_back(*it->key);
    }
    return out;
}

bool MdxDict::resource(const std::string &name, std::string &raw) const {
    if(!doc_) return false;
    // mdd 里的资源名带反斜杠前缀("\\png\\xxx.png")。界面那边习惯写正斜杠,所以
    // 找不到就把名里的斜杠换成反斜杠再来一次 —— 每个人都要记住这件事没道理。
    const Entry *e = find_exact(name);
    if(e && raw_value(*e, raw)) return true;
    if(name.find('/') == std::string::npos) return false;
    std::string win = name;
    for(char &c : win) {
        if(c == '/') c = '\\';
    }
    e = find_exact(win);
    return e && raw_value(*e, raw);
}

}  // namespace dict

}  // namespace dictapp
