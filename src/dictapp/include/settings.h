#pragma once

#include <string>

// 两套设置,分开存:
//
//   ~/.pjournal-lvgl/settings/<key>  ← 和 typix-launcher、pjournal、reader 共用。
//                                      主题和界面字号在这里,改完几个程序一起变
//                                      (见 Launcher/APPS.md 第 6 节)。
//   ~/.typix-dict/settings/<key>     ← 词典自己的。词典目录、正文字号这些只有它认。
//
// 都是「一键一文件」:文件名就是键,内容就是值(末尾换行会被去掉)。这样单个键读坏
// 不会连累其它键,手工 echo 一个值进去也能立刻生效。

namespace dictapp {

class Settings {
public:
    bool begin();

    // — 共用那份 —
    std::string shared(const std::string &key, const std::string &fallback = "") const;
    void set_shared(const std::string &key, const std::string &value);
    std::string theme() const;          // 认不出的主题名由界面那边退回 "dark"
    int ui_font_size() const;           // 24..60,默认 34
    // 界面字体。空串 = 让 FontManager 自己挑一支认中文的。和启动器共用同一个键,
    // 所以在哪边改都是几处一起变。
    std::string ui_font_file() const;
    std::string ui_font_bold_file() const;

    // — 词典自己那份 —
    std::string own(const std::string &key, const std::string &fallback = "") const;
    void set_own(const std::string &key, const std::string &value);

    // 词典库目录。默认 /mnt/sd/Dict。不存在时由界面提示,不由 ensure_dirs() 建。
    std::string library_dir() const;
    void set_library_dir(const std::string &dir);
    // 上一次用的词典目录名(词典库目录下的一级子目录名)。空串 = 还没选过,
    // 由界面挑第一部。
    std::string last_dict() const;
    void set_last_dict(const std::string &name);

    // 词条正文字号(像素)。和界面字号解耦 —— 排版参数不该跟着 UI 走。
    int entry_font_size() const;        // 16..72,默认 24
    int entry_line_height_pct() const;  // 100..250,默认 160
    int margin_px() const;              // 词条正文左右页边距,0..120,默认 24

    // — 数据 / 缓存的位置 —
    std::string data_dir() const;       // ~/.typix-dict
    std::string cache_dir() const;      // ~/.typix-dict/cache

    // 把上面这些目录都建出来。begin() 里调一次。
    void ensure_dirs() const;

private:
    std::string shared_dir() const;
    std::string own_dir() const;
};

extern Settings g_settings;

// 清掉共用键的内存缓存。pjournal 在同一个进程里可能改过主题/字号,
// 每次进入词典屏时重新读一遍。
void invalidate_shared_cache();

}  // namespace dictapp
