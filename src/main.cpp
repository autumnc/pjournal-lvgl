#include "app_ui.h"
#include "backlight.h"
#include "font_manager.h"
#include "journal_storage.h"
#include "linux_console.h"
#include "linux_ime.h"
#include "linux_input.h"
#include "settings.h"
#include "wifi_manager.h"

#include <lvgl.h>
#include <src/drivers/display/fb/lv_linux_fbdev.h>
#include <src/libs/freetype/lv_freetype.h>

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

#ifndef PJOURNAL_DEFAULT_WIDTH
#define PJOURNAL_DEFAULT_WIDTH 1024
#endif
#ifndef PJOURNAL_DEFAULT_HEIGHT
#define PJOURNAL_DEFAULT_HEIGHT 600
#endif
#ifndef PJOURNAL_DEFAULT_INPUT
#define PJOURNAL_DEFAULT_INPUT "/dev/input/event0"
#endif
#ifndef PJOURNAL_DEFAULT_EXTRA_INPUTS
#define PJOURNAL_DEFAULT_EXTRA_INPUTS "/dev/input/event1"
#endif

static uint32_t tick_ms() {
    timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

static const char *default_framebuffer() {
    const char *fb = getenv("PJOURNAL_FB");
    if(fb && *fb) return fb;
    return "/dev/fb0";
}

static int env_int(const char *name, int fallback) {
    const char *v = getenv(name);
    if(!v || !*v) return fallback;
    char *end = nullptr;
    long parsed = strtol(v, &end, 10);
    if(end == v || parsed <= 0 || parsed > 10000) return fallback;
    return (int)parsed;
}

static void start_input_list(const char *list) {
    if(!list || !*list) return;
    std::stringstream ss(list);
    std::string device;
    while(std::getline(ss, device, ',')) {
        size_t first = device.find_first_not_of(" \t");
        size_t last = device.find_last_not_of(" \t");
        if(first == std::string::npos) continue;
        linux_input_start(device.substr(first, last - first + 1));
    }
}

static void scan_fonts() {
    const char *font_dir = getenv("PJOURNAL_FONT_DIR");
    if(font_dir && *font_dir) {
        g_fonts.scan(font_dir);
        return;
    }
    g_fonts.scan(home_dir() + "/.fonts");
    if(!g_fonts.fonts().empty()) return;
    g_fonts.scan("/usr/share/fonts");
}

static void prepare_framebuffer(const char *path) {
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if(fd < 0) return;
    fb_var_screeninfo vinfo {};
    fb_fix_screeninfo finfo {};
    if(ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) == 0) {
        vinfo.xoffset = 0;
        vinfo.yoffset = 0;
        vinfo.activate = FB_ACTIVATE_NOW;
        ioctl(fd, FBIOPUT_VSCREENINFO, &vinfo);
    }
    if(ioctl(fd, FBIOGET_FSCREENINFO, &finfo) == 0 && finfo.smem_len > 0) {
        void *mem = mmap(nullptr, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if(mem != MAP_FAILED) {
            memset(mem, 0, finfo.smem_len);
            msync(mem, finfo.smem_len, MS_SYNC);
            munmap(mem, finfo.smem_len);
        }
    }
    close(fd);
}

int main() {
    linux_console_enter_graphics();
    g_settings.begin();
    // 存过档位才去动硬件;没设过就保留系统开机时给的那个亮度
    int backlight = g_settings.backlight_percent();
    if(backlight > 0) backlight_set_percent(backlight);
    // 用户上次关了 WiFi 电源:开机服务会重新上电,这里按设置再关一次
    if(g_wifi.power_control_available() && !g_settings.wifi_power()) {
        std::string ignored;
        g_wifi.set_power(false, ignored);
    }
    g_journal.begin();
    scan_fonts();

    lv_init();
    lv_tick_set_cb(tick_ms);

    const char *fb = default_framebuffer();
    prepare_framebuffer(fb);
    lv_display_t *disp = lv_linux_fbdev_create();
    lv_linux_fbdev_set_file(disp, fb);
    lv_display_set_resolution(disp,
                              env_int("PJOURNAL_WIDTH", PJOURNAL_DEFAULT_WIDTH),
                              env_int("PJOURNAL_HEIGHT", PJOURNAL_DEFAULT_HEIGHT));
    if(getenv("PJOURNAL_FB_FORCE_REFRESH")) lv_linux_fbdev_set_force_refresh(disp, true);

    lv_freetype_init(512);
    app_ui_create();

    const char *input = getenv("PJOURNAL_INPUT");
    if(input && *input) {
        linux_input_start(input);
    } else {
        bool console = linux_input_start_console();
        if(console) linux_input_start_console_modifiers();
        else linux_input_start(PJOURNAL_DEFAULT_INPUT);
    }
    const char *extra_inputs = getenv("PJOURNAL_INPUTS");
    start_input_list(extra_inputs && *extra_inputs ? extra_inputs : PJOURNAL_DEFAULT_EXTRA_INPUTS);

    while(!app_ui_should_quit()) {
        app_ui_tick();
        // 睡到下一个 LVGL timer 或界面建议的轮询间隔为止;按键会写 eventfd 把
        // 这里立刻叫醒,所以不必再用固定 5ms 空转。
        const uint32_t next = lv_timer_handler();
        g_linux_ime.flush_user_dict_idle();
        int wait_ms = app_ui_poll_interval_ms();
        if(next != LV_NO_TIMER_READY && next < (uint32_t)wait_ms) wait_ms = (int)next;
        if(wait_ms < 1) wait_ms = 1;
        linux_input_wait(wait_ms);
    }
    g_linux_ime.flush_user_dict_now();
    linux_console_restore();
    if(app_ui_reload_requested()) {
        // 原地换一份新进程:输入法、字体、主题这些只在启动时读的设置都能干净生效。
        // 必须 exec 真实路径而不是 /proc/self/exe,否则内核会把 comm 改成 "exe",
        // 部署脚本的 pkill -x pjournal-lvgl 就找不到进程了。
        char exe[4096] = {};
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if(n > 0) {
            exe[n] = 0;
            execl(exe, "pjournal-lvgl", (char *)nullptr);
        }
        _exit(1);
    }
    return 0;
}
