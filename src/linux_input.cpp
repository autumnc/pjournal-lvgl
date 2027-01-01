#include "linux_input.h"

#include "linux_console.h"

#include <lvgl.h>
#include <src/osal/lv_os.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <thread>
#include <unistd.h>

extern "C" void app_ui_handle_key(int key);
extern "C" void app_ui_request_quit();
extern "C" bool app_ui_is_main_screen();

static void dispatch_key(int key);

static uint64_t monotonic_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

static bool usb_kbd_toggle_available() {
    static int cached = -1;
    if(cached < 0) {
        cached = (access("/usr/local/bin/usb-kbd-on", X_OK) == 0 &&
                  access("/usr/local/bin/usb-kbd-off", X_OK) == 0)
                     ? 1
                     : 0;
    }
    return cached == 1;
}

static constexpr int APP_KEY_UP = 0x80;
static constexpr int APP_KEY_DOWN = 0x81;
static constexpr int APP_KEY_LEFT = 0x82;
static constexpr int APP_KEY_RIGHT = 0x83;
static constexpr int APP_KEY_IME_TOGGLE = 0x84;
static constexpr int APP_KEY_CTRL_ENTER = 0x85;
static constexpr int APP_KEY_SHIFT_UP = 0x86;
static constexpr int APP_KEY_SHIFT_DOWN = 0x87;
static constexpr int APP_KEY_SHIFT_LEFT = 0x88;
static constexpr int APP_KEY_SHIFT_RIGHT = 0x89;
static constexpr int APP_KEY_CTRL_I = 0x8A;
static constexpr int APP_KEY_FULLWIDTH_TOGGLE = 0x8B;
static constexpr int APP_KEY_TRAD_TOGGLE = 0x8C;
static constexpr int APP_KEY_LSHIFT_TAP = 0x8D;
static constexpr int APP_KEY_HOME = 0x8E;
static constexpr int APP_KEY_END = 0x8F;
static constexpr int APP_KEY_FILE_BASE = 0x90;
static constexpr int APP_KEY_UNORDERED_LIST = 0x9A;  // Ctrl+-:下一行插入无序列表
static constexpr int APP_KEY_ORDERED_LIST = 0x9B;    // Ctrl+0:插入有序列表
static constexpr int APP_KEY_PAGE_UP = 0xA0;
static constexpr int APP_KEY_PAGE_DOWN = 0xA1;
static constexpr int APP_KEY_SEARCH = 0xA2;
static constexpr int APP_KEY_HELP = 0xA3;
static constexpr int APP_KEY_REDO = 0xA4;
static constexpr int APP_KEY_IM_SWITCH = 0xA5;
static constexpr int APP_KEY_WIN_V = 0xA6;  // Alt/GUI+V:打开剪贴板历史
static constexpr int APP_KEY_CTRL_J = 0xA9;  // Ctrl+J:AI 聊天新建会话
static constexpr int APP_KEY_CTRL_H = 0xAA;  // Ctrl+H:显示/隐藏 AI 会话列表
static constexpr int APP_KEY_ALT_W = 0xAB;   // Alt/GUI+W:模板日记取天气
static constexpr int APP_KEY_MD_TOGGLE = 0xAC;  // Ctrl+M:Markdown 实时渲染开关
static constexpr int APP_KEY_TOC = 0xAD;        // Alt+O:大纲目录(TOC)
static constexpr int APP_KEY_F11 = 0xAE;        // F11:终端转发给 shell(tmux prefix)
static constexpr int APP_KEY_ALT_I = 0xAF;      // Alt/GUI+I:打开灵感面板
static constexpr int APP_KEY_ALT_Z = 0xB8;      // Alt/GUI+Z:折叠/展开标题
static constexpr int APP_KEY_ALT_C = 0xB9;      // Alt/GUI+C:ai对话
static constexpr int APP_KEY_ALT_D = 0xC0;      // Alt/GUI+D:浮窗查词典
static constexpr int APP_KEY_USB_KBD_TOGGLE = 0xC1;  // 长按半角/全角:切换 USB 键盘模式
static constexpr int APP_KEY_HEADING_BASE = 0xBA;  // Ctrl+1..6:当前行设为 1..6 级标题
static constexpr int APP_KEY_INLINE_CODE = 0xB6;   // Ctrl+@:选中文字代码化
static constexpr int APP_KEY_STRIKE = 0xB7;        // Ctrl+^:选中文字加删除线
// 修饰键单击(与 include/key_codes.h 的 KEY_MOD_TAP_* 一致):输入法拿它当字母选字键
static constexpr int APP_KEY_MOD_TAP_LCTRL = 0xB0;
static constexpr int APP_KEY_MOD_TAP_LGUI = 0xB1;
static constexpr int APP_KEY_MOD_TAP_LALT = 0xB2;
static constexpr int APP_KEY_MOD_TAP_RALT = 0xB3;
static constexpr int APP_KEY_MOD_TAP_RGUI = 0xB4;
static constexpr int APP_KEY_MOD_TAP_RCTRL = 0xB5;

// 修饰键 evdev code → 单击事件码;不是可单击修饰键返回 0
static int modifier_tap_key(int code) {
    switch(code) {
    case KEY_LEFTCTRL: return APP_KEY_MOD_TAP_LCTRL;
    case KEY_RIGHTCTRL: return APP_KEY_MOD_TAP_RCTRL;
    case KEY_LEFTALT: return APP_KEY_MOD_TAP_LALT;
    case KEY_RIGHTALT: return APP_KEY_MOD_TAP_RALT;
    case KEY_LEFTMETA: return APP_KEY_MOD_TAP_LGUI;
    case KEY_RIGHTMETA: return APP_KEY_MOD_TAP_RGUI;
    default: return 0;
    }
}

struct TapState {
    int code = 0;       // 按住的 evdev code,0 = 没按
    bool used = false;  // 按住期间按过别的键,抬起时不能再算单击
};

static void handle_tap_modifier(TapState &tap, int code, bool down) {
    if(down) {
        tap.code = code;
        tap.used = false;
    } else if(tap.code == code) {
        if(!tap.used) dispatch_key(modifier_tap_key(code));
        tap.code = 0;
    }
}

struct InputState {
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
    bool gui = false;
    bool left_shift_down = false;
    bool left_shift_used = false;
    TapState ctrl_tap;
    TapState alt_tap;
    TapState gui_tap;
};

// 控制台这条路上,tty 只送出按 K_XLATE 键表翻译后的字节,修饰键的信息到这里就丢了:
// Shift+Space 和裸空格一样是 0x20,Ctrl+Shift+F 和 Ctrl+F 一样是 0x06。所以另开线程直接
// 读输入设备,把修饰键状态记下来,补发那几个 tty 表达不出来的组合键,同时让 tty 线程把
// 重复的那一个字节丢掉。两个线程共享这几个标志,必须用原子量。
static std::atomic<bool> g_shift_held{false};
static std::atomic<bool> g_ctrl_held{false};
static std::atomic<bool> g_alt_held{false};
static std::atomic<bool> g_gui_held{false};
static std::atomic<bool> g_modifier_tap_live{false};
// 按住 Ctrl 时最近按下/按着的原始键码:用来分辨 tty 字节撞车的组合(Ctrl+3 的 ESC)。
static std::atomic<int> g_ctrl_last_key{0};

static bool console_byte_swallowed(uint8_t ch) {
    if(g_ctrl_held.load() && ch == '\r') return true;
    // Ctrl+H/Ctrl+I/Ctrl+J 的 tty 字节是 0x08/0x09/0x0A,会撞退格/Tab/回车;
    // 真正的组合键由 console_modifier_thread 补发专用码(见下),这里的重复字节丢掉。
    if(g_ctrl_held.load() && (ch == 0x08 || ch == 0x09 || ch == 0x0A)) return true;
    // Ctrl+4/5/6 的 tty 字节是 0x1c/0x1d/0x1f;真正的标题切换由修饰键线程按原始键码补发。
    if(g_ctrl_held.load() && (ch == 0x1c || ch == 0x1d || ch == 0x1f)) return true;
    // Alt/GUI+V:tty 可能只翻译出裸 'v',真正的事件由 console_modifier_thread 补发
    if((g_alt_held.load() || g_gui_held.load()) && (ch == 'v' || ch == 'V')) return true;
    // Alt/GUI+W 同理(tty 里是 ESC 'w' 或裸 'w')
    if((g_alt_held.load() || g_gui_held.load()) && (ch == 'w' || ch == 'W')) return true;
    if((g_alt_held.load() || g_gui_held.load()) && (ch == 'c' || ch == 'C')) return true;
    if((g_alt_held.load() || g_gui_held.load()) && (ch == 'd' || ch == 'D')) return true;
    if(!g_modifier_tap_live.load() || !g_shift_held.load()) return false;
    if(ch == ' ') return true;
    return g_ctrl_held.load() && (ch == 0x06 || ch == 0x1A || ch == 0x1F);
}

// 快捷编辑文件槽位:F1→1.txt … F9→9.txt,F10→0.txt。入参是 1..10 的键序号。
static int fkey_file_slot(int fkey_no) { return fkey_no % 10; }

static int shifted_digit(int code) {
    switch(code) {
    case KEY_1: return '!';
    case KEY_2: return '@';
    case KEY_3: return '#';
    case KEY_4: return '$';
    case KEY_5: return '%';
    case KEY_6: return '^';
    case KEY_7: return '&';
    case KEY_8: return '*';
    case KEY_9: return '(';
    case KEY_0: return ')';
    default: return 0;
    }
}

// 字母键在 input 码里是分三段排的(Q..P 是 16..25,A..L 是 30..38,Z..M 是 44..50),
// 按 KEY_A 等差推出来的字符是错的,必须查表。
static int letter_of(int code) {
    static const char qrow[] = "qwertyuiop";
    static const char arow[] = "asdfghjkl";
    static const char zrow[] = "zxcvbnm";
    if(code >= KEY_Q && code <= KEY_P) return qrow[code - KEY_Q];
    if(code >= KEY_A && code <= KEY_L) return arow[code - KEY_A];
    if(code >= KEY_Z && code <= KEY_M) return zrow[code - KEY_Z];
    return 0;
}

static int map_key(int code, const InputState &st) {
    if((st.alt || st.gui) && code == KEY_V) return APP_KEY_WIN_V;
    if((st.alt || st.gui) && code == KEY_W) return APP_KEY_ALT_W;
    if((st.alt || st.gui) && code == KEY_O) return APP_KEY_TOC;
    if((st.alt || st.gui) && code == KEY_I) return APP_KEY_ALT_I;
    if((st.alt || st.gui) && code == KEY_Z) return APP_KEY_ALT_Z;
    if((st.alt || st.gui) && code == KEY_C) return APP_KEY_ALT_C;
    if((st.alt || st.gui) && code == KEY_D) return APP_KEY_ALT_D;
    if(st.ctrl) {
        // Ctrl+@/^ 优先于 Ctrl+数字:美式键位用 Shift+2/6,设备键位 @/^ 占 KEY_LEFTBRACE/KEY_EQUAL
        if((code == KEY_2 && st.shift) || code == KEY_LEFTBRACE) return APP_KEY_INLINE_CODE;
        if((code == KEY_6 && st.shift) || code == KEY_EQUAL) return APP_KEY_STRIKE;
        if(code >= KEY_1 && code <= KEY_6) return APP_KEY_HEADING_BASE + (code - KEY_1);
        if(code == KEY_SPACE) return APP_KEY_IME_TOGGLE;
        if(code == KEY_0) return APP_KEY_ORDERED_LIST;
        if(code == KEY_ENTER) return APP_KEY_CTRL_ENTER;
        if(code == KEY_I) return APP_KEY_CTRL_I;
        if(code == KEY_J) return APP_KEY_CTRL_J;  // 撞 Enter 的 0x0A,给专用码
        if(code == KEY_H) return APP_KEY_CTRL_H;  // 撞 Backspace 的 0x08,给专用码
        if(code == KEY_M) return APP_KEY_MD_TOGGLE;  // 撞 Enter 的 0x0D,给专用码
        if(code == KEY_SLASH) return APP_KEY_SEARCH;
        if(code == KEY_MINUS) return APP_KEY_UNORDERED_LIST;
        // menu 键(KEY_LEFTMETA)已不再译成 PageUp;PageUp 改成 Ctrl+PageDown。
        if(code == KEY_PAGEDOWN) return APP_KEY_PAGE_UP;
        if(code == KEY_F) return st.shift ? APP_KEY_TRAD_TOGGLE : 0x06;
        if(code == KEY_Z) return st.shift ? APP_KEY_REDO : 0x1A;
        if(code == KEY_QUESTION || (st.shift && code == KEY_SLASH)) return APP_KEY_HELP;
        int c = letter_of(code);
        if(c) return c - 'a' + 1;
    }
    // F1-F10 直接对应快捷编辑的 10 个文件(F1→1.txt … F9→9.txt,F10→0.txt)。控制台模式下
    // 真键盘的 F 键由 tty 送出字符串序列(见 parse_csi_key),这里覆盖 PJOURNAL_INPUT 那条纯 evdev 路。
    if(!st.ctrl && !st.alt && code >= KEY_F1 && code <= KEY_F10)
        return APP_KEY_FILE_BASE + fkey_file_slot(code - KEY_F1 + 1);
    if(!st.ctrl && !st.alt && code == KEY_F11) return APP_KEY_F11;
    switch(code) {
    case KEY_UP: return st.shift ? APP_KEY_SHIFT_UP : APP_KEY_UP;
    case KEY_DOWN: return st.shift ? APP_KEY_SHIFT_DOWN : APP_KEY_DOWN;
    case KEY_LEFT: return st.shift ? APP_KEY_SHIFT_LEFT : APP_KEY_LEFT;
    case KEY_RIGHT: return st.shift ? APP_KEY_SHIFT_RIGHT : APP_KEY_RIGHT;
    case KEY_HOME: return APP_KEY_HOME;
    case KEY_END: return APP_KEY_END;
    case KEY_PAGEUP: return APP_KEY_PAGE_UP;
    case KEY_PAGEDOWN: return APP_KEY_PAGE_DOWN;
    case KEY_ESC: return 27;
    case KEY_BACKSPACE: return 8;
    case KEY_DELETE: return 127;
    case KEY_ENTER: return '\n';
    case KEY_TAB: return '\t';
    case KEY_SPACE: return st.shift ? APP_KEY_FULLWIDTH_TOGGLE : ' ';
    case KEY_MINUS: return st.shift ? '_' : '-';
    case KEY_EQUAL: return st.shift ? '+' : '=';
    case KEY_LEFTBRACE: return st.shift ? '{' : '[';
    case KEY_RIGHTBRACE: return st.shift ? '}' : ']';
    case KEY_BACKSLASH: return st.shift ? '|' : '\\';
    case KEY_SEMICOLON: return st.shift ? ':' : ';';
    case KEY_APOSTROPHE: return st.shift ? '"' : '\'';
    case KEY_GRAVE: return st.shift ? '~' : '`';
    case KEY_COMMA: return st.shift ? '<' : ',';
    case KEY_DOT: return st.shift ? '>' : '.';
    case KEY_SLASH: return st.shift ? '?' : '/';
    default: break;
    }
    int ch = letter_of(code);
    if(ch) return st.shift ? ch - 32 : ch;
    if(code >= KEY_1 && code <= KEY_0) {
        int shifted = shifted_digit(code);
        if(st.shift && shifted) return shifted;
        if(code == KEY_0) return '0';
        return '1' + code - KEY_1;
    }
    return 0;
}

static void dispatch_key_async(void *p) {
    int key = (int)(intptr_t)p;
    app_ui_handle_key(key);
}

// 输入线程 → 主循环的唤醒通道。主循环平时睡到下一个 LVGL timer 或最长轮询
// 间隔,按键排队后写一下 eventfd 让它立刻醒来跑 lv_timer_handler。
static int g_wake_fd = -1;
static std::once_flag g_wake_once;

static int wake_fd() {
    std::call_once(g_wake_once, [] {
        const int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if(fd >= 0) g_wake_fd = fd;
    });
    return g_wake_fd;
}

static void wake_main() {
    const int fd = wake_fd();
    if(fd < 0) return;
    const uint64_t one = 1;
    // EAGAIN:计数还没被消费,已经够唤醒一次,不用再写。
    ssize_t w = write(fd, &one, sizeof one);
    (void)w;
}

static void dispatch_key(int key) {
    if(!key) return;
    // 这里跑在输入线程上,而 lv_async_call → lv_timer_create → lv_ll_ins_head 是往
    // lv_timer_handler 正在遍历的那条定时器链表里**无锁插节点**(lv_timer_handler 全程
    // 握着 lv_lock)。控制台模式下最多 18 条输入线程同时按,链表被改坏的几率很高,
    // 表现为 lv_timer_handler 里遍历走不出来 —— 界面冻死、进程还活着。
    // 必须和 lv_timer_handler 用同一把锁。
    lv_lock();
    lv_async_call(dispatch_key_async, (void *)(intptr_t)key);
    lv_unlock();
    wake_main();
}

void linux_input_wait(int timeout_ms) {
    const int fd = wake_fd();
    if(fd < 0) {
        if(timeout_ms > 0) usleep((useconds_t)timeout_ms * 1000);
        return;
    }
    struct pollfd p {};
    p.fd = fd;
    p.events = POLLIN;
    const int pr = poll(&p, 1, timeout_ms);
    if(pr > 0) {
        uint64_t v;
        while(read(fd, &v, sizeof v) > 0) {}
    }
}

static bool read_byte(int fd, uint8_t &ch) {
    ssize_t n = read(fd, &ch, 1);
    return n == 1;
}

static int parse_csi_key(const std::string &seq) {
    if(seq == "[A") return APP_KEY_UP;
    if(seq == "[B") return APP_KEY_DOWN;
    if(seq == "[C") return APP_KEY_RIGHT;
    if(seq == "[D") return APP_KEY_LEFT;
    if(seq == "[H" || seq == "[1~") return APP_KEY_HOME;
    if(seq == "[F" || seq == "[4~") return APP_KEY_END;
    if(seq == "[5~") return APP_KEY_PAGE_UP;
    // Ctrl+PageDown = PageUp。设备键表把这一组合直译成 0xA0(见 dm200_console.map),
    // 这里覆盖外接键盘:tty 仍然只发 [6~,按住 Ctrl 的原始事件由修饰键线程记录。
    if(seq == "[6~") return g_ctrl_held.load() ? APP_KEY_PAGE_UP : APP_KEY_PAGE_DOWN;
    if(seq == "[3~") return 127;
    if(seq == "[1;2A") return APP_KEY_SHIFT_UP;
    if(seq == "[1;2B") return APP_KEY_SHIFT_DOWN;
    if(seq == "[1;2C") return APP_KEY_SHIFT_RIGHT;
    if(seq == "[1;2D") return APP_KEY_SHIFT_LEFT;
    // F 键:keymap 把 F1-F5 定成 \033[[A..\033[[E,F6-F10 定成 \033[17~..\033[21~。
    // 不认的话会掉进下面的 fallback 变成裸 Esc(在主页上等于打开设置)。
    if(seq.size() == 3 && seq[0] == '[' && seq[1] == '[' && seq[2] >= 'A' && seq[2] <= 'E') {
        int slot = seq[2] - 'A' + 1;
        return APP_KEY_FILE_BASE + fkey_file_slot(slot);
    }
    if(seq == "[23~") return APP_KEY_F11;
    if(seq.size() >= 3 && seq[0] == '[' && seq.back() == '~') {
        int n = atoi(seq.c_str() + 1);
        if(n >= 17 && n <= 21)
            return APP_KEY_FILE_BASE + fkey_file_slot(n - 17 + 6);
    }
    return 0;
}

static int open_console_input_fd() {
    int fd = open("/dev/tty", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if(fd >= 0) {
        int mode = 0;
        if(ioctl(fd, KDGETMODE, &mode) == 0) return fd;
        close(fd);
    }
    fd = open(linux_console_active_tty().c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if(fd >= 0) {
        int mode = 0;
        if(ioctl(fd, KDGETMODE, &mode) == 0) return fd;
        close(fd);
    }
    return -1;
}

static void console_input_thread() {
    int fd = open_console_input_fd();
    if(fd < 0) return;
    tcflush(fd, TCIFLUSH);

    while(true) {
        uint8_t ch = 0;
        ssize_t n = read(fd, &ch, 1);
        if(n != 1) {
            // 没有按键时阻塞等,别 5ms 空转:空闲时这就是每秒 200 次唤醒。
            struct pollfd p {};
            p.fd = fd;
            p.events = POLLIN;
            // 切走 VT 时 fd 可能一直报 ERR/HUP,别让它变成更快的空转。
            if(poll(&p, 1, -1) < 0) {
                if(errno != EINTR) usleep(100000);
            } else if(p.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                usleep(100000);
            }
            continue;
        }

        if(ch == 0) {
            // Ctrl+@ 与 Ctrl+Space 在 tty 里都是 0x00,这里分不出来;
            // 由 console_modifier_thread 按实际键位补发,这边的重复字节丢掉。
            if(g_ctrl_held.load()) continue;
            dispatch_key(APP_KEY_IME_TOGGLE);
            continue;
        }
        if(ch == 0x1e) {
            dispatch_key(APP_KEY_STRIKE);  // Ctrl+^
            continue;
        }
        if(ch == 0x7f) {
            dispatch_key(8);
            continue;
        }
        if(ch != 0x1b) {
            if(!console_byte_swallowed(ch)) dispatch_key(ch);
            continue;
        }
        if(g_ctrl_held.load()) {
            // Ctrl+3 在键表里也是 ESC;等修饰键线程确认原始键码。
            for(int i = 0; i < 10 && g_ctrl_last_key.load() == 0; ++i) usleep(1000);
            if(g_ctrl_last_key.load() == KEY_3) continue;
        }

        std::string seq;
        for(int i = 0; i < 8; ++i) {
            usleep(1000);
            uint8_t next = 0;
            if(!read_byte(fd, next)) break;
            seq.push_back((char)next);
            if((next >= 'A' && next <= 'Z') || next == '~') break;
        }
        // Alt+V 在 tty 里是 ESC 'v';修饰键线程已经补发 KEY_WIN_V,这里别再当成裸 Esc。
        if(seq.size() == 1 && seq[0] == 'v' && (g_alt_held.load() || g_gui_held.load()))
            continue;
        // Alt+W 同理(ESC 'w')
        if(seq.size() == 1 && seq[0] == 'w' && (g_alt_held.load() || g_gui_held.load()))
            continue;
        // Alt+O 同理(ESC 'o');真正的 KEY_TOC 由修饰键线程补发
        if(seq.size() == 1 && seq[0] == 'o' && (g_alt_held.load() || g_gui_held.load()))
            continue;
        // Alt+I 同理(ESC 'i');真正的 KEY_ALT_I 由修饰键线程补发
        if(seq.size() == 1 && (seq[0] == 'i' || seq[0] == 'I') &&
           (g_alt_held.load() || g_gui_held.load()))
            continue;
        // Alt+Z 同理(ESC 'z');真正的 KEY_ALT_Z 由修饰键线程补发
        if(seq.size() == 1 && (seq[0] == 'z' || seq[0] == 'Z') &&
           (g_alt_held.load() || g_gui_held.load()))
            continue;
        // Alt+C / Alt+D 同理(ESC 'c' / ESC 'd')
        if(seq.size() == 1 && (seq[0] == 'c' || seq[0] == 'C') &&
           (g_alt_held.load() || g_gui_held.load()))
            continue;
        if(seq.size() == 1 && (seq[0] == 'd' || seq[0] == 'D') &&
           (g_alt_held.load() || g_gui_held.load()))
            continue;
        int key = parse_csi_key(seq);
        // 有 USB 键盘切换脚本时,F11(半角/全角)交给 console_modifier_thread 按原始
        // 键位区分短按/长按,这里的 tty 字节(含按住时的重复)丢掉。
        if(key == APP_KEY_F11 && usb_kbd_toggle_available()) continue;
        dispatch_key(key ? key : 27);
    }
}

bool linux_input_start_console() {
    int fd = open_console_input_fd();
    if(fd < 0) return false;
    close(fd);
    std::thread(console_input_thread).detach();
    return true;
}

static void input_thread(std::string device) {
    int fd = open(device.c_str(), O_RDONLY | O_CLOEXEC);
    if(fd < 0) return;
    InputState st;
    input_event ev {};
    while(read(fd, &ev, sizeof(ev)) == sizeof(ev)) {
        if(ev.type != EV_KEY) continue;
        bool down = ev.value != 0;
        if(ev.code == KEY_LEFTSHIFT) {
            if(down) {
                st.left_shift_down = true;
                st.left_shift_used = false;
                st.shift = true;
                if(st.ctrl_tap.code) st.ctrl_tap.used = true;
                if(st.alt_tap.code) st.alt_tap.used = true;
                if(st.gui_tap.code) st.gui_tap.used = true;
            } else {
                if(st.left_shift_down && !st.left_shift_used) dispatch_key(APP_KEY_LSHIFT_TAP);
                st.left_shift_down = false;
                st.shift = false;
            }
            continue;
        }
        if(ev.code == KEY_RIGHTSHIFT) {
            if(down) {
                if(st.ctrl_tap.code) st.ctrl_tap.used = true;
                if(st.alt_tap.code) st.alt_tap.used = true;
                if(st.gui_tap.code) st.gui_tap.used = true;
            }
            st.shift = down;
            continue;
        }
        if(ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) {
            st.ctrl = down;
            handle_tap_modifier(st.ctrl_tap, ev.code, down);
            if(down) {
                if(st.alt_tap.code) st.alt_tap.used = true;
                if(st.gui_tap.code) st.gui_tap.used = true;
                if(st.shift) st.ctrl_tap.used = true;
            }
            continue;
        }
        if(ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) {
            st.alt = down;
            handle_tap_modifier(st.alt_tap, ev.code, down);
            if(down) {
                if(st.ctrl_tap.code) st.ctrl_tap.used = true;
                if(st.gui_tap.code) st.gui_tap.used = true;
                if(st.shift || st.ctrl) st.alt_tap.used = true;
            }
            continue;
        }
        if(ev.code == KEY_LEFTMETA || ev.code == KEY_RIGHTMETA) {
            st.gui = down;
            handle_tap_modifier(st.gui_tap, ev.code, down);
            if(down) {
                if(st.ctrl_tap.code) st.ctrl_tap.used = true;
                if(st.alt_tap.code) st.alt_tap.used = true;
                if(st.shift || st.ctrl || st.alt) st.gui_tap.used = true;
            }
            continue;
        }
        if(!down) continue;
        if(st.left_shift_down) st.left_shift_used = true;
        if(st.ctrl_tap.code) st.ctrl_tap.used = true;
        if(st.alt_tap.code) st.alt_tap.used = true;
        if(st.gui_tap.code) st.gui_tap.used = true;
        if(!st.ctrl && !st.alt && ev.code == KEY_Q && app_ui_is_main_screen()) {
            app_ui_request_quit();
            continue;
        }
        // Alt/GUI+V 按住不放时内核会持续发 value==2 的重复事件;那会让刚弹出来的
        // 剪贴板菜单被反复开/关。这里只放行第一次按下。
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_V) continue;
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_W) continue;
        // Alt+O 打开大纲目录:同上,按住不放的重复事件会反复开关
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_O) continue;
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_I) continue;
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_Z) continue;
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_C) continue;
        if(ev.value == 2 && (st.alt || st.gui) && ev.code == KEY_D) continue;
        // Ctrl+M 开关渲染:按住不放会连续翻转
        if(ev.value == 2 && st.ctrl && ev.code == KEY_M) continue;
        if(ev.value == 2 && st.ctrl &&
           ((ev.code >= KEY_1 && ev.code <= KEY_6) || ev.code == KEY_0 ||
            ev.code == KEY_MINUS || ev.code == KEY_LEFTBRACE || ev.code == KEY_EQUAL))
            continue;
        int key = map_key(ev.code, st);
        dispatch_key(key);
    }
    close(fd);
}

bool linux_input_start(const std::string &device) {
    std::thread(input_thread, device).detach();
    return true;
}

// 控制台模式下普通按键由 tty 负责(它连键表翻译一起送来了),这里只补 tty 表达不出来
// 的那几个组合键,以及单独的左 Shift 轻点。非键盘设备不含这些键位,读了也不会动作。
static void console_modifier_thread(std::string device) {
    int fd = open(device.c_str(), O_RDONLY | O_CLOEXEC);
    if(fd < 0) return;
    g_modifier_tap_live = true;
    bool left_down = false;
    bool used = false;
    // Ctrl+Shift 轻点切输入法方案。combo_used 记的是「这一对按住期间按过第三个键」,
    // 有的话就是 Ctrl+Shift+F/Z// 那类组合,不能再当成轻点。
    bool combo_used = false;
    TapState ctrl_tap, alt_tap, gui_tap;
    bool half_down = false;
    bool half_fired = false;
    uint64_t half_down_ms = 0;
    input_event ev {};
    while(read(fd, &ev, sizeof(ev)) == sizeof(ev)) {
        if(ev.type != EV_KEY) continue;
        bool down = ev.value != 0;
        if(ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) {
            if(ev.code == KEY_LEFTSHIFT) {
                if(down) {
                    left_down = true;
                    used = false;
                } else {
                    if(left_down && !used) {
                        if(g_ctrl_held.load()) {
                            if(!combo_used) {
                                dispatch_key(APP_KEY_IM_SWITCH);
                                ctrl_tap.used = true;
                            }
                        } else {
                            dispatch_key(APP_KEY_LSHIFT_TAP);
                        }
                    }
                    left_down = false;
                }
            }
            if(down) {
                // Shift 加入组合时,别的修饰键就不是"单击"了
                if(ctrl_tap.code) ctrl_tap.used = true;
                if(alt_tap.code) alt_tap.used = true;
                if(gui_tap.code) gui_tap.used = true;
                if(g_ctrl_held.load()) combo_used = false;
            }
            g_shift_held = down;
            continue;
        }
        if(ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) {
            if(down) {
                if(g_shift_held.load()) combo_used = false;
                g_ctrl_held = true;
                ctrl_tap.code = ev.code;
                ctrl_tap.used = g_shift_held.load() || alt_tap.code != 0 || gui_tap.code != 0;
            } else {
                // 先松 Ctrl 也算轻点,但要把 used 立起来,免得随后松 Shift 又发一次
                if(g_shift_held.load() && !combo_used) {
                    dispatch_key(APP_KEY_IM_SWITCH);
                    used = true;
                    ctrl_tap.used = true;
                }
                g_ctrl_held = false;
                g_ctrl_last_key = 0;
                handle_tap_modifier(ctrl_tap, ev.code, false);
            }
            continue;
        }
        if(ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) {
            if(down) {
                alt_tap.code = ev.code;
                alt_tap.used = g_shift_held.load() || g_ctrl_held.load() || gui_tap.code != 0;
            } else {
                handle_tap_modifier(alt_tap, ev.code, false);
            }
            g_alt_held = down;
            continue;
        }
        if(ev.code == KEY_LEFTMETA || ev.code == KEY_RIGHTMETA) {
            if(down) {
                gui_tap.code = ev.code;
                gui_tap.used = g_shift_held.load() || g_ctrl_held.load() || alt_tap.code != 0;
            } else {
                handle_tap_modifier(gui_tap, ev.code, false);
            }
            g_gui_held = down;
            continue;
        }
        if((ev.code == KEY_GRAVE || ev.code == KEY_F11) && usb_kbd_toggle_available()) {
            uint64_t now = monotonic_ms();
            if(ev.value == 1) {
                half_down = true;
                half_fired = false;
                half_down_ms = now;
                if(g_ctrl_held.load()) g_ctrl_last_key = ev.code;
                if(left_down) used = true;
                if(ctrl_tap.code) ctrl_tap.used = true;
                if(alt_tap.code) alt_tap.used = true;
                if(gui_tap.code) gui_tap.used = true;
                if(g_ctrl_held.load() && g_shift_held.load()) combo_used = true;
            } else if(ev.value == 2) {
                if(half_down && !half_fired && now - half_down_ms >= 1500) {
                    half_fired = true;
                    dispatch_key(APP_KEY_USB_KBD_TOGGLE);
                }
            } else if(ev.value == 0) {
                if(half_down) {
                    bool fired = half_fired;
                    half_down = false;
                    half_fired = false;
                    if(!fired) {
                        if(now - half_down_ms >= 1500)
                            dispatch_key(APP_KEY_USB_KBD_TOGGLE);
                        else
                            dispatch_key(APP_KEY_F11);
                    }
                }
            }
            continue;
        }
        if(!down) continue;
        if(g_ctrl_held.load()) g_ctrl_last_key = ev.code;
        if(left_down) used = true;
        if(ctrl_tap.code) ctrl_tap.used = true;
        if(alt_tap.code) alt_tap.used = true;
        if(gui_tap.code) gui_tap.used = true;
        if(g_ctrl_held.load() && g_shift_held.load()) combo_used = true;
        // Alt/GUI+V 打开剪贴板历史。只认按下的那一次(ev.value==1),按住不放的重复
        // 事件(value==2)会把刚弹出的菜单立刻再关掉。
        if(ev.value == 1 && ev.code == KEY_V && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_WIN_V);
            continue;
        }
        // Alt/GUI+W:模板日记取天气(tty 那头只翻译出裸 'w')
        if(ev.value == 1 && ev.code == KEY_W && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_ALT_W);
            continue;
        }
        // Alt/GUI+O:大纲目录(tty 那头是 ESC 'o')
        if(ev.value == 1 && ev.code == KEY_O && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_TOC);
            continue;
        }
        // Alt/GUI+I:打开灵感面板(tty 那头是 ESC 'i')
        if(ev.value == 1 && ev.code == KEY_I && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_ALT_I);
            continue;
        }
        // Alt/GUI+Z:折叠/展开标题(tty 那头是 ESC 'z')
        if(ev.value == 1 && ev.code == KEY_Z && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_ALT_Z);
            continue;
        }
        // Alt/GUI+C:ai对话(tty 那头是 ESC 'c')
        if(ev.value == 1 && ev.code == KEY_C && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_ALT_C);
            continue;
        }
        // Alt/GUI+D:浮窗查词典(tty 那头是 ESC 'd')
        if(ev.value == 1 && ev.code == KEY_D && (g_alt_held.load() || g_gui_held.load())) {
            dispatch_key(APP_KEY_ALT_D);
            continue;
        }
        // Ctrl+J/Ctrl+H/Ctrl+I/Ctrl+M:tty 那头是 0x0A/0x08/0x09/0x0D(撞回车/退格/Tab),
        // 这里补发专用码。
        if(ev.value == 1 && g_ctrl_held.load() && !g_shift_held.load()) {
            if(ev.code == KEY_J) { dispatch_key(APP_KEY_CTRL_J); continue; }
            if(ev.code == KEY_H) { dispatch_key(APP_KEY_CTRL_H); continue; }
            if(ev.code == KEY_I) { dispatch_key(APP_KEY_CTRL_I); continue; }
            if(ev.code == KEY_M) { dispatch_key(APP_KEY_MD_TOGGLE); continue; }
            if(ev.code == KEY_LEFTBRACE) { dispatch_key(APP_KEY_INLINE_CODE); continue; }
            if(ev.code == KEY_SPACE) { dispatch_key(APP_KEY_IME_TOGGLE); continue; }
            // Ctrl+0 在设备键表里是 0x00;Ctrl+- 没有控制映射,都要补发
            if(ev.code == KEY_0) { dispatch_key(APP_KEY_ORDERED_LIST); continue; }
            if(ev.code == KEY_MINUS) { dispatch_key(APP_KEY_UNORDERED_LIST); continue; }
            // Ctrl+1..6:切当前行标题级别
            if(ev.code >= KEY_1 && ev.code <= KEY_6) {
                dispatch_key(APP_KEY_HEADING_BASE + (ev.code - KEY_1));
                continue;
            }
        }
        if(ev.value == 1 && g_ctrl_held.load() && g_shift_held.load() && ev.code == KEY_2) {
            dispatch_key(APP_KEY_INLINE_CODE);
            continue;
        }
        if(ev.value == 1 && g_ctrl_held.load() && g_shift_held.load() && ev.code == KEY_6) {
            dispatch_key(APP_KEY_STRIKE);
            continue;
        }
        if(g_ctrl_held && g_shift_held) {
            if(ev.code == KEY_F) dispatch_key(APP_KEY_TRAD_TOGGLE);
            else if(ev.code == KEY_Z) dispatch_key(APP_KEY_REDO);
            else if(ev.code == KEY_SLASH || ev.code == KEY_QUESTION) dispatch_key(APP_KEY_HELP);
            continue;
        }
        // Ctrl+Space 走 tty 的 0x00(输入法开关),别在这里抢
        if(g_shift_held && !g_ctrl_held && ev.code == KEY_SPACE)
            dispatch_key(APP_KEY_FULLWIDTH_TOGGLE);
    }
    close(fd);
}

// 键盘未必挂在 event0(枚举顺序会变),所以整个 /dev/input/event* 都开一遍,开不了就算了。
bool linux_input_start_console_modifiers() {
    for(int i = 0; i < 16; ++i) {
        std::string path = "/dev/input/event" + std::to_string(i);
        if(access(path.c_str(), R_OK) == 0)
            std::thread(console_modifier_thread, path).detach();
    }
    return true;
}
