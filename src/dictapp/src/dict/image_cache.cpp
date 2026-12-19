#include "dict/image_cache.h"

#include "dict/dict_log.h"
#include "dict/mdx_dict.h"
#include "dict/resource_name.h"

// 只拿声明;实现体在 stb_image_impl.cpp(那边挂了 -w)。
#include "stb_image.h"

namespace dictapp {

namespace dict {

namespace {

// 解码后的像素上限。按 1024×768 的屏算,16MB ≈ 5000 屏满幅 —— 一部词条翻来翻去也
// 用不掉。超了从最老的开始扔。
constexpr size_t kMaxImageBytes = 16u * 1024u * 1024u;

size_t image_bytes(const ImageCache::Image &img) {
    return img.pixels.size() * sizeof(uint32_t) + sizeof(ImageCache::Image);
}

}  // namespace

const ImageCache::Image *ImageCache::get(const std::string &src) {
    if(src.empty()) return nullptr;
    const auto hit = cache_.find(src);
    if(hit != cache_.end()) return hit->second.get();
    if(mdd_ == nullptr) return nullptr;

    std::string raw;
    std::string used;
    for(const std::string &cand : resource_candidates(src)) {
        if(mdd_->resource(cand, raw) && !raw.empty()) {
            used = cand;
            break;
        }
    }
    if(used.empty()) {
        log_verbose("图片不在 mdd 里:%s", src.c_str());
        return nullptr;
    }

    int w = 0, h = 0, channels = 0;
    // 只要 RGBA 四通道:词条里的 GIF 有透明底,PNG 也有,统一按 alpha 走。
    unsigned char *rgba = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(raw.data()),
                                                (int)raw.size(), &w, &h, &channels, 4);
    if(rgba == nullptr) {
        log_verbose("解不开的图:%s(%s,%zu 字节:%s)", src.c_str(), used.c_str(), raw.size(),
                    stbi_failure_reason());
        return nullptr;
    }

    auto img = std::make_unique<Image>();
    img->width = w;
    img->height = h;
    img->pixels.resize((size_t)w * (size_t)h);
    // stb 给的是 R,G,B,A 字节序;画布要的是 0xAARRGGBB 这种与字节序无关的写法。
    for(size_t i = 0; i < img->pixels.size(); ++i) {
        const unsigned char *p = rgba + i * 4;
        img->pixels[i] = ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) |
                         (uint32_t)p[2];
    }
    stbi_image_free(rgba);

    bytes_ += image_bytes(*img);
    Image *out = img.get();
    cache_.emplace(src, std::move(img));
    order_.push_back(src);
    evict_to(kMaxImageBytes);
    return out;
}

void ImageCache::evict_to(size_t budget) {
    // 至少留一张:刚解出来的那张自己就可能超预算(一张满幅位图),这时候把它也扔了
    // 就等于每帧重解一遍。
    while(bytes_ > budget && order_.size() > 1) {
        const std::string &oldest = order_.front();
        const auto it = cache_.find(oldest);
        if(it != cache_.end()) {
            bytes_ -= image_bytes(*it->second);
            cache_.erase(it);
        }
        order_.pop_front();
    }
}

void ImageCache::clear() {
    cache_.clear();
    order_.clear();
    bytes_ = 0;
}

}  // namespace dict

}  // namespace dictapp
