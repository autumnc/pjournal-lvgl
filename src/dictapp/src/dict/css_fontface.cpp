#include "dict/css_fontface.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace dictapp {

namespace dict {

namespace {

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

// 大小写不敏感地找 needle,从 from 开始。
size_t find_ci(const std::string &hay, const std::string &needle, size_t from) {
    if(needle.empty() || hay.size() < needle.size()) return std::string::npos;
    for(size_t i = from; i + needle.size() <= hay.size(); ++i) {
        size_t j = 0;
        while(j < needle.size() &&
              std::tolower((unsigned char)hay[i + j]) == (unsigned char)needle[j])
            ++j;
        if(j == needle.size()) return i;
    }
    return std::string::npos;
}

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while(a < b && is_space(s[a])) ++a;
    while(b > a && is_space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// 去掉一层引号:CSS 里 font-family 和 url() 的值可能带 ' 或 "。
std::string unquote(const std::string &s) {
    if(s.size() >= 2 && (s.front() == '\'' || s.front() == '"') && s.back() == s.front())
        return s.substr(1, s.size() - 2);
    return s;
}

std::string lower(std::string s) {
    for(char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// `U+20000-2FFFF` / `U+26`。注意 real 词典里 range 的破折号**可能是 EN DASH**
// (万象指掌的 `U+E000–F8FF` 就是 U+2013,不是 ASCII 的 '-'),吃了这个才能对上。
bool parse_range(const std::string &s, size_t &i, uint32_t &lo, uint32_t &hi) {
    if(i + 2 >= s.size() || (s[i] != 'U' && s[i] != 'u') || s[i + 1] != '+') return false;
    i += 2;
    uint32_t v = 0;
    size_t digits = 0;
    while(i < s.size()) {
        const char c = s[i];
        int d = -1;
        if(c >= '0' && c <= '9') d = c - '0';
        else if(c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if(c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if(d < 0) break;
        v = v * 16 + (uint32_t)d;
        ++i;
        ++digits;
    }
    if(digits == 0) return false;
    lo = v;
    hi = v;
    if(i < s.size() && s[i] == '-') {
        ++i;
    } else if(i + 2 < s.size() && (unsigned char)s[i] == 0xE2 &&
              (unsigned char)s[i + 1] == 0x80 &&
              ((unsigned char)s[i + 2] == 0x93 || (unsigned char)s[i + 2] == 0x94)) {
        i += 3;  // EN DASH / EM DASH
    } else {
        return true;
    }
    uint32_t w = 0;
    size_t d2 = 0;
    while(i < s.size()) {
        const char c = s[i];
        int d = -1;
        if(c >= '0' && c <= '9') d = c - '0';
        else if(c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if(c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if(d < 0) break;
        w = w * 16 + (uint32_t)d;
        ++i;
        ++d2;
    }
    if(d2 > 0) hi = w;
    return true;
}

// 一个 @font-face 块体里的声明 → 规则。src 只取第一个 url(),local() 分支直接跳过
// —— 设备上没有那些商用字体,一律走 mdd 里那份。
void parse_block(const std::string &body, FontFaceRule &out) {
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    size_t pos = 0;
    while(pos < body.size()) {
        size_t semi = body.find(';', pos);
        if(semi == std::string::npos) semi = body.size();
        const std::string decl = body.substr(pos, semi - pos);
        pos = semi + 1;

        const size_t colon = decl.find(':');
        if(colon == std::string::npos) continue;
        const std::string name = lower(trim(decl.substr(0, colon)));
        const std::string value = trim(decl.substr(colon + 1));

        if(name == "font-family") {
            out.family = unquote(trim(value));
        } else if(name == "src") {
            const size_t at = find_ci(value, "url(", 0);
            if(at == std::string::npos) continue;
            const size_t open = at + 4;  // 跳过 "url(" 本身,值从下一个字节开始
            const size_t close = value.find(')', open);  // url() 里不会有嵌套括号
            if(close == std::string::npos) continue;
            out.url = unquote(trim(value.substr(open, close - open)));
        } else if(name == "unicode-range") {
            size_t i = 0;
            while(i < value.size()) {
                uint32_t a = 0, b = 0;
                if(parse_range(value, i, a, b)) {
                    if(a < lo) lo = a;
                    if(b > hi) hi = b;
                }
                while(i < value.size() && value[i] != ',') ++i;
                ++i;
            }
        }
    }
    if(lo != 0xFFFFFFFFu) {
        out.range_lo = lo;
        out.range_hi = hi;
        out.has_range = true;
    }
}

}  // namespace

std::vector<FontFaceRule> extract_font_faces(std::string &css) {
    std::vector<FontFaceRule> out;
    size_t at = 0;
    while(true) {
        const size_t mark = find_ci(css, "@font-face", at);
        if(mark == std::string::npos) break;
        size_t i = mark + 10;
        while(i < css.size() && is_space(css[i])) ++i;
        if(i >= css.size() || css[i] != '{') {  // 不是块,跳过这个词继续找
            at = mark + 10;
            continue;
        }
        // 找配对的 '}':跳过引号里的内容,块体里不该有嵌套大括号。
        size_t j = i + 1;
        char quote = 0;
        while(j < css.size()) {
            const char c = css[j];
            if(quote != 0) {
                if(c == quote) quote = 0;
            } else if(c == '\'' || c == '"') {
                quote = c;
            } else if(c == '}') {
                break;
            }
            ++j;
        }
        FontFaceRule rule;
        parse_block(css.substr(i + 1, j - i - 1), rule);
        if(!rule.family.empty()) out.push_back(std::move(rule));
        // 连同块后那个换行一起抹掉,免得留给 litehtml 一堆空行。
        size_t end = (j < css.size()) ? j + 1 : j;
        if(end < css.size() && css[end] == '\r') ++end;
        if(end < css.size() && css[end] == '\n') ++end;
        css.erase(mark, end - mark);
        at = mark;
    }
    return out;
}

std::string widest_family_list(const std::string &css) {
    std::string best;
    size_t best_commas = 0;
    size_t i = 0;
    while((i = css.find("font-family", i)) != std::string::npos) {
        const size_t colon = css.find(':', i);
        if(colon == std::string::npos) break;
        size_t end = css.find_first_of(";}", colon);
        if(end == std::string::npos) end = css.size();
        const std::string val = css.substr(colon + 1, end - colon - 1);
        i = colon + 1;
        size_t commas = 0;
        for(char c : val) {
            if(c == ',') ++commas;
        }
        if(commas > best_commas) {
            best_commas = commas;
            best = val;
        }
    }
    size_t b = 0, e = best.size();
    while(b < e && (unsigned char)best[b] <= ' ') ++b;
    while(e > b && (unsigned char)best[e - 1] <= ' ') --e;
    for(size_t k = b; k < e; ++k) {
        if(best[k] == '\n' || best[k] == '\r' || best[k] == '\t') best[k] = ' ';
    }
    return best.substr(b, e - b);
}

size_t repair_css_braces(std::string &css) {
    // 块栈记的是「这个块是 at-rule 还是样式规则」—— 样式规则里只能放声明,所以它里面
    // 再冒出 '{' 就是漏了 '}'。
    enum Kind { AtRule, StyleRule };
    std::vector<Kind> stack;
    std::string out;
    out.reserve(css.size() + 8);
    // 当前语句(选择器/prelude)的首字符是不是 '@'。语句边界是 ';' '{' '}';注释和字符串
    // 整段跳过、不算首字符 —— 漏算了就会把 `/*注释*/\n@media …` 认成样式规则。
    bool stmt_at = false;
    bool stmt_started = false;
    size_t fixed = 0;

    for(size_t i = 0; i < css.size();) {
        const char c = css[i];
        if(c == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            const size_t end = css.find("*/", i + 2);
            const size_t stop = end == std::string::npos ? css.size() : end + 2;
            out.append(css, i, stop - i);
            i = stop;
            continue;
        }
        if(c == '\'' || c == '"') {  // content:"{" 之类,整段照抄
            size_t j = i + 1;
            while(j < css.size() && css[j] != c) {
                if(css[j] == '\\' && j + 1 < css.size()) ++j;
                ++j;
            }
            if(j < css.size()) ++j;
            out.append(css, i, j - i);
            i = j;
            continue;
        }
        if(c == '{') {
            if(!stack.empty() && stack.back() == StyleRule) {
                out += '}';  // 上一条样式规则漏了 '}',先把它关上
                stack.pop_back();
                ++fixed;
            }
            out += '{';
            stack.push_back(stmt_at ? AtRule : StyleRule);
            stmt_at = stmt_started = false;
            ++i;
            continue;
        }
        if(c == '}') {
            if(!stack.empty()) stack.pop_back();
            out += '}';
            stmt_at = stmt_started = false;
            ++i;
            continue;
        }
        if(c == ';') {
            out += c;
            stmt_at = stmt_started = false;
            ++i;
            continue;
        }
        if(!stmt_started && !is_space(c)) {
            stmt_started = true;
            stmt_at = c == '@';
        }
        out += c;
        ++i;
    }
    if(fixed > 0) css.swap(out);
    return fixed;
}

}  // namespace dict

}  // namespace dictapp
