#include "dict/font_cache.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <unistd.h>

#include "dict/dict_log.h"
#include "file_util.h"
#include "util.h"

namespace dictapp {

namespace dict {

namespace {

// 清单第一行。格式以后要是变了,这一行跟着变,老缓存自然被认成无效。
constexpr const char kManifestHead[] = "dict-font-cache 1";

std::vector<std::string> split_lines(const std::string &text) {
    std::vector<std::string> out;
    size_t i = 0;
    while(i < text.size()) {
        const size_t nl = text.find('\n', i);
        const size_t end = nl == std::string::npos ? text.size() : nl;
        if(end > i) out.push_back(text.substr(i, end - i));
        if(nl == std::string::npos) break;
        i = nl + 1;
    }
    return out;
}

// 这个目录是我们自己建的、只有一级:清单 + 每条一个 .bin。
void remove_flat_dir(const std::string &dir) {
    for(const DirEntry &e : list_dir(dir)) {
        if(!e.is_dir) remove_file_if_exists(e.path);
    }
    rmdir(dir.c_str());
}

std::string bin_path(const std::string &dir, size_t idx) {
    return dir + "/" + std::to_string(idx) + ".bin";
}

// 上一次写到一半就被打断(掉电、被杀)会留下 <key>.tmp.<pid> —— 一个就有几十 MB,
// 掉几次电就能把盘撑满。每次开缓存顺手扫一遍,把残骸清掉。
void sweep_stale_tmp(const std::string &key_dir) {
    const std::string root = font_cache_root();
    if(key_dir.size() <= root.size() + 1) return;
    const std::string base = key_dir.substr(root.size() + 1);
    static const char kTmp[] = ".tmp.";
    for(const DirEntry &e : list_dir(root)) {
        if(!e.is_dir || e.name.size() < base.size() + sizeof(kTmp) - 1) continue;
        if(e.name.compare(0, base.size(), base) != 0) continue;
        if(e.name.compare(base.size(), sizeof(kTmp) - 1, kTmp) != 0) continue;
        remove_flat_dir(e.path);
    }
}

bool write_file(const std::string &path, const void *data, size_t size) {
    FILE *f = fopen(path.c_str(), "wb");
    if(f == nullptr) return false;
    const bool ok = size == 0 || fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

}  // namespace

std::string font_cache_root() { return home_dir() + "/.typix-dict/fontcache"; }

std::string font_cache_key(const std::string &mdd_path, const std::string &css_path) {
    // 把「路径 + 大小 + 修改时间」串成一条再哈希。任一项变了 key 就变 —— 这正是
    // 「词典被换掉了」的判据,比只哈希路径可靠得多。
    auto stamp = [](const std::string &path, std::string &out) {
        out += path;
        out += ':';
        out += std::to_string(path.empty() ? 0 : file_size(path));
        out += ':';
        out += std::to_string(path.empty() ? 0 : file_mtime(path));
    };
    std::string seed;
    stamp(mdd_path, seed);
    seed += '|';
    stamp(css_path, seed);
    return hashed_file_name(seed);
}

FontCache::FontCache(const std::string &key) {
    dir_ = font_cache_root() + "/" + key;
    tmp_dir_ = dir_ + ".tmp." + std::to_string((long)getpid());
    sweep_stale_tmp(dir_);
}

FontCache::~FontCache() {
    // 没 commit 就散伙:临时目录留着没用,下次重新攒。
    if(writing_ && !committed_) remove_flat_dir(tmp_dir_);
}

bool FontCache::valid(const std::vector<FontFaceRule> &rules) const {
    if(rules.empty()) return false;
    const std::vector<std::string> lines = split_lines(read_whole_file(dir_ + "/manifest.txt"));
    if(lines.size() != rules.size() + 1) return false;
    if(lines[0] != kManifestHead) return false;
    for(size_t i = 0; i < rules.size(); ++i) {
        unsigned idx = 0;
        char kind = 0;
        long long size = 0;
        if(std::sscanf(lines[i + 1].c_str(), "%u %c %lld", &idx, &kind, &size) != 3)
            return false;
        if(idx != i) return false;
        if(kind == 'm') continue;  // 这条当初就取不到,记下来免得每次重试
        if(kind != 'p') return false;
        // 字节文件得在,而且大小跟清单写的一致 —— 半截文件(比如盘满)不能当命中。
        if(file_size(bin_path(dir_, i)) != size) return false;
    }
    return true;
}

bool FontCache::load_bytes(size_t idx, std::vector<uint8_t> &out) const {
    const std::string raw = read_whole_file(bin_path(dir_, idx));
    if(raw.empty()) return false;
    out.assign(raw.begin(), raw.end());
    return true;
}

std::string FontCache::entry_path(size_t idx) const { return bin_path(dir_, idx); }
std::string FontCache::sfnt_path(size_t idx) const {
    return dir_ + "/" + std::to_string(idx) + ".sfnt";
}

bool FontCache::entry_size(size_t idx, size_t &out) const {
    const int64_t size = file_size(entry_path(idx));
    if(size <= 0) return false;
    out = (size_t)size;
    return true;
}

void FontCache::put_bytes(size_t idx, const std::vector<uint8_t> &bytes) {
    if(broken_ || committed_) return;
    if(!writing_) {
        // 上一轮的残骸先清掉,不然 rename 那一步会因为目标非空而失败。
        remove_flat_dir(tmp_dir_);
        if(!ensure_dir_path(tmp_dir_)) {
            broken_ = true;
            return;
        }
        writing_ = true;
    }
    if(!write_file(bin_path(tmp_dir_, idx), bytes.data(), bytes.size())) {
        broken_ = true;
        return;
    }
    lines_.push_back(std::to_string(idx) + " p " + std::to_string(bytes.size()));
}

void FontCache::put_missing(size_t idx) {
    if(broken_ || committed_) return;
    if(!writing_) {
        remove_flat_dir(tmp_dir_);
        if(!ensure_dir_path(tmp_dir_)) {
            broken_ = true;
            return;
        }
        writing_ = true;
    }
    lines_.push_back(std::to_string(idx) + " m 0");
}

bool FontCache::commit() {
    if(broken_ || committed_ || !writing_) return false;
    std::string manifest = std::string(kManifestHead) + "\n";
    for(const std::string &line : lines_) {
        manifest += line;
        manifest += '\n';
    }
    if(!write_file(tmp_dir_ + "/manifest.txt", manifest.data(), manifest.size())) {
        broken_ = true;
        remove_flat_dir(tmp_dir_);
        return false;
    }
    // 正式目录里那份旧的先挪开再说 —— 直接 rename 到非空目录上会失败。这一步不是
    // 原子的,但崩在这儿最多是「这次没缓存」,下次重来即可:缓存只是省时间。
    remove_flat_dir(dir_);
    if(rename(tmp_dir_.c_str(), dir_.c_str()) != 0) {
        log_verbose("字体缓存改名失败(%s),这次不用缓存", dir_.c_str());
        remove_flat_dir(tmp_dir_);
        broken_ = true;
        return false;
    }
    committed_ = true;
    return true;
}

bool write_font_cache_sfnt(const std::string &path, const void *data, size_t size) {
    const std::string tmp = path + ".tmp";
    if(!write_file(tmp, data, size)) {
        remove_file_if_exists(tmp);
        return false;
    }
    if(rename(tmp.c_str(), path.c_str()) != 0) {
        remove_file_if_exists(tmp);
        return false;
    }
    return true;
}

}  // namespace dict

}  // namespace dictapp
