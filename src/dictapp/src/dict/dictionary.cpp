#include "dict/dictionary.h"

#include "file_util.h"

#include <algorithm>

namespace dictapp {

namespace dict {

namespace {

// 取目录里第一份该扩展名的文件。多份时按文件名排序取第一 —— 词典目录里
// 正常只有一份 mdx,排序只是为了让「有两份」这件事有确定的行为。
std::string first_with_ext(const std::string &dir, const std::string &ext) {
    std::vector<std::string> hits;
    for(const DirEntry &e : list_dir(dir)) {
        if(e.is_dir) continue;
        if(path_ext(e.name) == ext) hits.push_back(e.path);
    }
    if(hits.empty()) return std::string();
    std::sort(hits.begin(), hits.end());
    return hits.front();
}

}  // namespace

long long Dictionary::total_bytes() const {
    long long n = 0;
    if(!mdx_path.empty()) n += file_size(mdx_path);
    if(!mdd_path.empty()) n += file_size(mdd_path);
    return n;
}

Dictionary load_dictionary(const std::string &dir) {
    Dictionary d;
    d.dir = dir;
    d.name = path_basename(dir);
    d.mdx_path = first_with_ext(dir, ".mdx");
    if(d.mdx_path.empty()) return d;  // 没 mdx 的目录不是词典
    d.mdd_path = first_with_ext(dir, ".mdd");
    d.css_path = first_with_ext(dir, ".css");
    return d;
}

std::vector<Dictionary> scan_dictionaries(const std::string &root) {
    std::vector<Dictionary> out;
    if(!dir_exists(root)) return out;

    std::vector<DirEntry> entries = list_dir(root);
    for(const DirEntry &e : entries) {
        if(!e.is_dir) continue;
        Dictionary d = load_dictionary(e.path);
        if(!d.ok()) continue;
        out.push_back(std::move(d));
    }

    // 也认「.mdx 直接放在库目录里」的摆法:每份 mdx 自当一部词典,显示名取文件名
    // (去掉扩展名)。mdd/css 优先找同名的,没有就沿用子目录那套「取目录里第一份」。
    const std::string first_mdd = first_with_ext(root, ".mdd");
    const std::string first_css = first_with_ext(root, ".css");
    for(const DirEntry &e : entries) {
        if(e.is_dir || path_ext(e.name) != ".mdx") continue;
        Dictionary d;
        d.dir = root;
        d.mdx_path = e.path;
        d.name = e.name.substr(0, e.name.size() - 4);
        const std::string sibling_mdd = path_join(root, d.name + ".mdd");
        const std::string sibling_css = path_join(root, d.name + ".css");
        d.mdd_path = file_exists(sibling_mdd) ? sibling_mdd : first_mdd;
        d.css_path = file_exists(sibling_css) ? sibling_css : first_css;
        out.push_back(std::move(d));
    }

    std::sort(out.begin(), out.end(),
              [](const Dictionary &a, const Dictionary &b) { return a.name < b.name; });
    return out;
}

}  // namespace dict

}  // namespace dictapp
