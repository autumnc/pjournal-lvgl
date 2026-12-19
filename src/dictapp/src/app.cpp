#include "app.h"

#include "settings.h"
#include "theme.h"
#include "ui.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace dictapp {

namespace {

std::mutex g_queue_mutex;
std::vector<std::function<void()>> g_queue;
std::vector<int> g_key_queue;
std::atomic<bool> g_dirty{true};
std::atomic<bool> g_quit{false};

uint32_t now_ms_impl() {
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

}  // namespace

void app_post(std::function<void()> fn) {
    if(!fn) return;
    {
        std::lock_guard<std::mutex> lock(g_queue_mutex);
        g_queue.push_back(std::move(fn));
    }
    g_dirty.store(true);
}

void app_post_key(int key) {
    if(!key) return;
    {
        std::lock_guard<std::mutex> lock(g_queue_mutex);
        g_key_queue.push_back(key);
    }
    g_dirty.store(true);
}

void app_create() {
    g_settings.begin();
    theme_reload();
    ui_init();
    g_dirty.store(true);
}

void app_drain() {
    std::vector<std::function<void()>> closures;
    {
        std::lock_guard<std::mutex> lock(g_queue_mutex);
        closures.swap(g_queue);
    }
    for(auto &fn : closures) fn();
}

void app_tick() {
    if(!ui_is_active()) {
        app_drain();
        return;
    }
    // 先按键后闭包:键盘事件带时序(长按判定、双击),闭包是各种 IO 的回执,
    // 让"手"先于"数据"到达,界面不会先闪一下旧数据再被按键改写。
    std::vector<int> keys;
    std::vector<std::function<void()>> closures;
    {
        std::lock_guard<std::mutex> lock(g_queue_mutex);
        keys.swap(g_key_queue);
        closures.swap(g_queue);
    }
    for(const int key : keys) ui_handle_key(key);
    for(auto &fn : closures) fn();

    if(g_dirty.exchange(false)) ui_render();
}

bool app_should_quit() { return g_quit.load(); }

void app_request_quit() {
    // 让界面把阅读进度 / 统计数据落盘。这一步必须在置退出标志之前 ——
    // 主循环一看到标志就往下走,不会再给界面机会。
    ui_shutdown();
    g_quit.store(true);
}

void app_tap(int x, int y) { ui_handle_tap(x, y); }

void app_drag(int dy) { ui_handle_drag(dy); }

bool app_long_press(int x, int y) { return ui_handle_long_press(x, y); }

void app_select_move(int x, int y) { ui_handle_select_move(x, y); }

void app_select_end() { ui_handle_select_end(); }

void app_key(int key) { app_post_key(key); }

uint32_t app_now_ms() { return now_ms_impl(); }

void app_invalidate() { g_dirty.store(true); }

void app_notice(const std::string &text) {
    // 提示条归界面管(要按当前主题画),这里只把话递过去。工作线程也会调,
    // 所以还是走队列回主线程。
    ui_notice(text);
}

}  // namespace dictapp
