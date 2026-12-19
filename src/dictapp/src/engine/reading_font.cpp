#include "engine/reading_font.h"

namespace dictapp {

namespace reader {

namespace {

// 缓存键里的版本位:哪天改了字体度量或合成方式(比如换掉连字表),把它加一,
// 旧的排版缓存就整批作废,不用去猜哪台设备上是哪一版。
constexpr uint32_t kFingerprintSeed = 0x52445231u;  // "RDR1"

uint32_t fnv1a(const std::string &s, uint32_t h) {
    for(unsigned char c : s) {
        h ^= (uint32_t)c;
        h *= 16777619u;
    }
    return h;
}

}  // namespace

void ReadingFont::clear() {
    // 顺序要紧:chain_ 存的是 faces_ 的裸指针,先拆链;faces_ 里的 FreeType face
    // 借的是 blobs_ 的字节,再放 face;最后才轮到字节。
    chain_ = FontChain{};
    faces_.clear();
    styles_.clear();
    blobs_.clear();
    loaded_paths_.clear();
    fingerprint_ = 0;
}

freeink::book::RenderFont *ReadingFont::primary_face() {
    return faces_.empty() ? nullptr : faces_.front().get();
}

uint8_t ReadingFont::primary_style() const { return styles_.empty() ? 0 : styles_.front(); }

bool ReadingFont::add_borrowed_face(freeink::book::RenderFont *face, uint8_t styleFlags) {
    return face != nullptr && chain_.add(face, styleFlags);
}

bool ReadingFont::add_face_memory(std::vector<uint8_t> blob, uint8_t styleFlags) {
    if(blob.empty()) return false;

    // 先把字节搬进 blobs_ 再建 face:FreeType 借的是容器里那块内存,搬完地址才
    // 定下来。blobs_ 扩容只会搬 vector 对象本身,里面那块堆内存不动,所以先前挂上
    // 的 face 借的地址一直有效。
    blobs_.push_back(std::move(blob));
    std::unique_ptr<FreeTypeFont> face(new FreeTypeFont());
    if(!face->initMemory(blobs_.back().data(), blobs_.back().size())) {
        blobs_.pop_back();
        return false;
    }
    if(!chain_.add(face.get(), styleFlags)) {
        blobs_.pop_back();
        return false;
    }
    faces_.push_back(std::move(face));
    styles_.push_back(styleFlags);

    // 内嵌字体没有路径可认,指纹按内容算 —— 换一份字体文件必须换一套排版缓存。
    uint32_t content = 2166136261u;
    for(uint8_t b : blobs_.back()) {
        content ^= b;
        content *= 16777619u;
    }
    fingerprint_ = fnv1a("|mem" + std::to_string(blobs_.back().size()), fingerprint_);
    fingerprint_ ^= content;
    return true;
}

bool ReadingFont::load(const std::string &regular, const std::string &bold,
                       const std::string &fallback) {
    clear();

    // 挂不上去(文件不在、不是矢量字体)就算了:兜底链本来就是能少一环是一环,
    // 但 regular 上不去就整套没用。
    auto add_face = [this](const std::string &path, uint8_t style) {
        if(path.empty()) return false;
        std::unique_ptr<FreeTypeFont> face(new FreeTypeFont());
        if(!face->init(path)) return false;
        if(!chain_.add(face.get(), style)) return false;
        faces_.push_back(std::move(face));
        styles_.push_back(style);
        loaded_paths_.push_back(path);
        return true;
    };

    if(!add_face(regular, freeink::book::StyleNone)) {
        clear();
        return false;
    }
    // 顺序即优先级:粗体排在 regular 之后,兜底排在最后。FontChain 挑 face 时
    // 同分取先挂的那个,所以 regular 永远优先。
    add_face(bold, freeink::book::StyleBold);
    add_face(fallback, freeink::book::StyleNone);

    // 指纹只认真正挂上的那些 —— 写了个不存在的粗体路径,度量并不会跟着变,
    // 不该让缓存白白作废。
    uint32_t fingerprint = kFingerprintSeed;
    for(const std::string &path : loaded_paths_) fingerprint = fnv1a(path, fingerprint);
    fingerprint_ = fnv1a("|" + std::to_string(faces_.size()), fingerprint);
    return true;
}

}  // namespace reader

}  // namespace dictapp
