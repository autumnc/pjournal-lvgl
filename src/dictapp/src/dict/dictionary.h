#pragma once

#include <string>
#include <vector>

namespace dictapp {

namespace dict {

// 一部词典的落地位置。目录约定(见 APPS.md / 计划):
//
//   /mnt/sd/Dict/<词典名>/<词典名>.mdx     正文
//   /mnt/sd/Dict/<词典名>/<词典名>.mdd     资源(图片、内嵌字体),可选
//   /mnt/sd/Dict/<词典名>/Style0001.css    样式表,可选(名字不限,取目录里第一张)
//
// 也可以把 mdx/mdd/css 直接放在 /mnt/sd/Dict/ 里,显示名取 mdx 的文件名。
// 目录名就是显示名 —— 和「app 文件名即显示名」是同一条约定。
struct Dictionary {
    std::string dir;       // 完整目录路径
    std::string name;      // 目录名 = 显示名
    std::string mdx_path;
    std::string mdd_path;  // 可能为空
    std::string css_path;  // 可能为空

    bool ok() const { return !mdx_path.empty(); }
    // mdx + mdd 的字节数。词条库列表要显示个头。
    long long total_bytes() const;
};

// 扫 root 下的一级子目录和直接放在 root 里的 .mdx,收出所有能找到的。按显示名排序。
// root 不存在或读不出来就给空表 —— 「没有词典」是最常见的开局,不当错误。
std::vector<Dictionary> scan_dictionaries(const std::string &root);

// 把 dir 当成一部词典读一遍(见上面的目录约定)。不是词典目录就给 ok() 为 false 的。
Dictionary load_dictionary(const std::string &dir);

}  // namespace dict

}  // namespace dictapp
