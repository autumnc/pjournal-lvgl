#pragma once

#include <lvgl.h>

#include <cstdint>
#include <functional>
#include <string>

// 主线程闭包队列。阻塞的活(网络请求、EPUB 解析、排版、封面解码)在工作线程上做完,
// 把「结果怎么落到状态里」这段捕获成闭包投回来 —— 只有主线程会碰 LVGL 对象。
//
// 队列本身只有一把自己的互斥锁。这里刻意**不**走 lv_async_call:那条路要在别的
// 线程里碰 LVGL 的定时器链表,而 LV_USE_OS=NONE 时 lv_lock 是空宏,根本挡不住。
// 主循环每 5ms 转一圈,app_tick() 在主线程上排空,延迟可以忽略。
namespace dictapp {

void app_post(std::function<void()> fn);

// 输入线程投键用。和 app_post 同一条队列,只是先过一遍当前界面的热键路由。
void app_post_key(int key);

// 主线程上做:排空队列 → 需要的话重画。
void app_create();
void app_tick();
// 只排空队列,不重画。词典屏不在前台时也要跑,免得工作线程的结果堆着。
void app_drain();

bool app_should_quit();
// △ 键和电源菜单的「回到启动器」都走这条:先让界面把该存的存掉,再置退出标志。
void app_request_quit();

// 触摸点击。命中表由界面层维护,这里只负责转给当前屏。
void app_tap(int x, int y);

// 触摸拖动。dy 是这一步相对上一步的纵向位移(手指往下拖为正)。滚不动的屏直接
// 忽略 —— 路由在界面层,这里只负责转交。
void app_drag(int dy);

// 长按(按住不动半秒)。界面收下了返回 true:手指还按着,接下来每一步都会走
// app_select_move,松手走 app_select_end。没收下(浮层开着、按在状态栏上、这一屏
// 压根不吃长按)返回 false,这一下按旧规矩算点按。
bool app_long_press(int x, int y);

// 选字拖动中。给的是绝对位置不是增量 —— 选区的另一头就在手指底下,增量累积起来
// 会跟丢。手指挪出正文也没关系,界面自己夹回页面里。
void app_select_move(int x, int y);

// 松手。选区就此定下,界面弹菜单问要拿它干什么。
void app_select_end();

// 界面自己造一个键(点了个按钮、点了个菜单项)。和真实按键走同一条路由。
void app_key(int key);

// 单调毫秒。倒计时/浮层的过期判断都用它。
uint32_t app_now_ms();

// 让下一轮 app_tick() 重画。重复调是廉价的。
void app_invalidate();

// 底部提示条上的一句话。
void app_notice(const std::string &text);

}  // namespace dictapp
