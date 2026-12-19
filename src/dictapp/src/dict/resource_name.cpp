#include "dict/resource_name.h"

#include <algorithm>

namespace dictapp {

namespace dict {

namespace {

// %XX。URL 里名字带空格的图片就靠它。
std::string percent_decode(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for(size_t i = 0; i < s.size(); ++i) {
        if(s[i] == '%' && i + 2 < s.size()) {
            const auto hex = [](char c) -> int {
                if(c >= '0' && c <= '9') return c - '0';
                if(c >= 'a' && c <= 'f') return c - 'a' + 10;
                if(c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
            if(hi >= 0 && lo >= 0) {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string basename_of(const std::string &path) {
    const size_t at = path.find_last_of("/\\");
    return at == std::string::npos ? path : path.substr(at + 1);
}

}  // namespace

std::vector<std::string> resource_candidates(const std::string &url_in) {
    std::vector<std::string> out;
    if(url_in.empty()) return out;

    std::string s = percent_decode(url_in);
    // 查询串/锚点不属于资源名。
    const size_t cut = s.find_first_of("?#");
    if(cut != std::string::npos) s.resize(cut);
    // file:///a/b.png 与 file://host/a/b.png 都退成 /a/b.png。
    if(s.compare(0, 7, "file://") == 0) {
        s.erase(0, 7);
        if(!s.empty() && s[0] != '/') {
            const size_t slash = s.find('/');
            s = slash == std::string::npos ? std::string() : s.substr(slash);
        }
    }
    // 开头的 ./ 和 / 都去掉,后面统一补一个反斜杠。
    while(s.compare(0, 2, "./") == 0) s.erase(0, 2);
    while(!s.empty() && s[0] == '/') s.erase(0, 1);
    if(s.empty()) return out;

    std::string win = s;
    for(char &c : win) {
        if(c == '/') c = '\\';
    }
    out.push_back("\\" + win);  // 主候选:mdd 里就是这个写法
    if(win != s) out.push_back(s);  // 万一有的 mdd 就按原样存

    // 路径对不上、但文件名对得上 —— 有些词条的 src 目录名跟 mdd 里不一致。
    const std::string base = basename_of(win);
    if(base != win && !base.empty()) {
        const std::string cand = "\\" + base;
        if(std::find(out.begin(), out.end(), cand) == out.end()) out.push_back(cand);
    }
    return out;
}

}  // namespace dict

}  // namespace dictapp
