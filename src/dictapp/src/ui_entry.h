#pragma once

#include <lvgl.h>

#include <string>

#include "dict/dictionary.h"

// 词条视图:一条词条的正文,可卷、可改字号。
//
// 正文不是 LVGL 控件,是一块我们自己维护像素的画布 —— litehtml 排版 + FreeType
// 栅格化的结果直接写进那块内存,LVGL 只负责把它推到屏幕上(和 reader 的阅读页
// 同一个路子)。所以这里有两个入口:render() 管画布这种长生命周期的东西,draw()
// 管每帧重建的 chrome(标题栏、加载态)。
namespace dictapp {

namespace ui_entry {

// 打开一部词典。异步 —— 内嵌字体是秒级的事,不能卡在首帧上。词条视图的视口尺寸
// 只有这里知道(标题栏多高是这边定的),所以由这边发起。
void open_dict(const dict::Dictionary &d);

// 查一个词条并显示(异步)。调用方随后就该切到这一屏 —— 它会先画加载态。
void lookup(const std::string &key);

// 视口/字号变了重排(异步)。字号只有这里能改。
void relayout();

// 当前会话的视口/字号和全屏词条视口对不上时重排一次。浮窗查词用别的视口跑过
// 同一个会话,回到词典屏时靠这里把版面拉回全屏。
void ensure_viewport();

// 屏幕尺寸或界面字号变了 —— 标题栏高度跟着变,画布的缓冲区尺寸得重算。
void refresh_geometry();

// 离开词典屏时把画布从 root 上摘掉并释放缓冲区。
void release_canvas();

// 画布挂到 root 下(root 是长生命周期那个,不是每帧重建的 layer)。
void render(lv_obj_t *root);
// chrome 画到 layer 上。
void draw(lv_obj_t *layer);
// 切屏时把画布藏起来 —— 它是 root 的孩子,不会跟着 layer 一起没。
void set_visible(bool visible);

// 键盘。收下了返回 true。
bool key(int key);
// 触摸拖动。dy 是这一步相对上一步的纵向位移(手指往下拖为正)。
void drag(int dy);

// 当前查到的词条名(busy 时是正在查的那个)。换词典后要让新词典重跑上次那条时
// 拿它当参数。
const std::string &current_key();

}  // namespace ui_entry

}  // namespace dictapp
