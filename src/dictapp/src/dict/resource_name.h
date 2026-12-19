#pragma once

#include <string>
#include <vector>

namespace dictapp {

namespace dict {

// CSS 的 url(...) / HTML 的 src= 里写的东西 → 该去 mdd 里找的资源名候选,按优先级。
//
// mdd 里的名字是 Windows 风格、带前导反斜杠的(见 test_dict 打出来的 `\y\4559.png`),
// 而正文里写的是 URL 风格,两种写法都出现过:
//   "y/4559.png"            → "\y\4559.png"
//   "/zgzxdcd/R2006.png"    → "\zgzxdcd\R2006.png"
//   "./FSung-SW-Ext.woff"   → "\FSung-SW-Ext.woff"
//   "file:///a/b.png"       → "\a\b.png"
// 还要兜住「路径对不上、只有文件名对得上」的情况,所以最后再给一个 basename 候选。
std::vector<std::string> resource_candidates(const std::string &url);

}  // namespace dict

}  // namespace dictapp
