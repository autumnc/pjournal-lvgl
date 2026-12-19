#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dictapp {

namespace dict {

class MdxDict;

// mdd 里的图片 → 0xAARRGGBB 像素。词条正文里那张图、以及 CSS 里的
// background-image 都从这里取。
//
// 词典的图是 GIF/PNG/JPEG 混着来的(万象指掌里有 11 万张,以 PNG 为主,还有一批
// GIF),所以用 stb_image 一个解码器全包 —— 它是单头文件、公共领域,主机和 aarch64
// 上编出来完全一样,也不用把 LVGL 的解码器拖进 dict_core。
//
// 缓存是 FIFO 淘汰 + 字节上限:词条翻页时会不停换图,不设上限就是漏内存;而精致的
// LRU 在 400MB 的设备上没有必要 —— 一张词条的图通常十几张、几百 KB,淘汰几轮就走完
// 了一屏。
class ImageCache {
public:
    ImageCache() = default;
    ImageCache(const ImageCache &) = delete;
    ImageCache &operator=(const ImageCache &) = delete;

    struct Image {
        std::vector<uint32_t> pixels;  // 0xAARRGGBB,紧排
        int width = 0;
        int height = 0;
    };

    // 换词典时重指。缓存不清(资源名撞了也是同一张图)。
    void set_source(const MdxDict *mdd) { mdd_ = mdd; }

    // src 是 HTML/CSS 里的原样写法(可能带 file://、./、百分号转义)。
    // 找不到、或格式不认识,给 nullptr。
    const Image *get(const std::string &src);

    void clear();
    size_t count() const { return cache_.size(); }
    size_t bytes() const { return bytes_; }

private:
    void evict_to(size_t budget);

    const MdxDict *mdd_ = nullptr;
    std::map<std::string, std::unique_ptr<Image>> cache_;
    std::list<std::string> order_;  // 插入序,FIFO 淘汰用
    size_t bytes_ = 0;
};

}  // namespace dict

}  // namespace dictapp
