#pragma once

#include <lvgl.h>

#include <string>

// 搜索屏,启动就落在这里:上面一个输入框,下面是以当前输入开头的词条列表。
//
// 输入法走 fcitx5+rime(和 reader 的编辑器同一个后端),没有它也能用 —— 键盘直打的
// 拉丁字母照旧进输入框,只是打不出中文。
namespace dictapp {

namespace ui_search {

// 开屏的收尾:挂上输入法、把输入框清空。
void init();

// 主循环每圈调一次(不必等 dirty)。词典装载完要把候选补上,靠这里发现。
void tick();

// 画到 layer 上。命中表已经 begin() 过。
void draw(lv_obj_t *layer);

// 键盘。收下了返回 true。
bool key(int key);

// 触摸拖动。dy 是这一步相对上一步的纵向位移(手指往下拖为正)。
void drag(int dy);

// 当前输入框里的内容。
const std::string &query();
// 在光标处插入一段文字(外部注入/剪贴板粘贴)。
void insert_text(const std::string &text);
// 换词典后要把上次查的那条填回输入框(并刷出候选)。
void set_query(const std::string &text);

// 光标停在候选表上的哪一条;表空返回空串。
const std::string &selected();

}  // namespace ui_search

}  // namespace dictapp
