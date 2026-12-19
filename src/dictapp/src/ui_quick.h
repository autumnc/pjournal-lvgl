#pragma once

#include <lvgl.h>

#include <string>

namespace dictapp {

namespace ui_quick {

void open(lv_obj_t *parent);
void close();
bool active();
void tick();
bool key(int key);
bool insert_text(const std::string &text);
bool paste_text(const std::string &text);
lv_obj_t *textarea();

}  // namespace ui_quick

}  // namespace dictapp
