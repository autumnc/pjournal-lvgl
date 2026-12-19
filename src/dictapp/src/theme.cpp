#include "theme.h"

#include "settings.h"

#include <cstring>

namespace dictapp {

Theme g_theme;

namespace {

// paper/ink 是阅读页专用的:
//   暗色主题 → paper 略浅于 bg、ink 略暗于 fg,夜里看长文不刺眼;
//   纸色主题 → 直接用 bg/fg(sepia 那张本来就是为了当纸)。
const ThemeDef k_themes[] = {
    {"dark", "黑底白字", 0x000000, 0xffffff, 0xaaaaaa, 0xffffff, 0x7fb4ff, 0x14171c, 0xdfe3e8},
    {"light", "白底黑字", 0xffffff, 0x000000, 0x555555, 0x111111, 0x1f4e79, 0xfaf9f7, 0x1a1a1a},
    {"contrast", "高对比", 0x000000, 0xffffff, 0xc8c8c8, 0xffffff, 0xffffff, 0x000000, 0xffffff},
    {"sepia", "纸质 Sepia", 0xf4ecd8, 0x4a3f35, 0x9c8b70, 0x8a6b3f, 0x6b4a24, 0xf4ecd8, 0x4a3f35},
    {"solarized_dark", "Solarized 暗", 0x002b36, 0x839496, 0x586e75, 0x268bd2, 0x2aa198, 0x002b36,
     0x93a1a1},
    {"solarized_light", "Solarized 亮", 0xfdf6e3, 0x657b83, 0x93a1a1, 0x268bd2, 0x268bd2, 0xfdf6e3,
     0x586e75},
    {"gruvbox_dark", "Gruvbox 暗", 0x282828, 0xebdbb2, 0x928374, 0xfe8019, 0x83a598, 0x282828,
     0xd5c4a1},
    {"gruvbox_light", "Gruvbox 亮", 0xfbf1c7, 0x3c3836, 0x928374, 0xaf3a03, 0x076678, 0xfbf1c7,
     0x3c3836},
    {"nord", "Nord", 0x2e3440, 0xd8dee9, 0x6c7a96, 0x88c0d0, 0x81a1c1, 0x2e3440, 0xd8dee9},
    {"dracula", "Dracula", 0x282a36, 0xf8f8f2, 0x6272a4, 0xbd93f9, 0xff79c6, 0x282a36, 0xf8f8f2},
};

}  // namespace

const ThemeDef *theme_def(const std::string &id) {
    for(const ThemeDef &t : k_themes)
        if(id == t.id) return &t;
    return &k_themes[0];
}

const std::vector<ThemeDef> &theme_table() {
    static const std::vector<ThemeDef> table(std::begin(k_themes), std::end(k_themes));
    return table;
}

const ThemeDef &theme_current() { return *theme_def(g_settings.theme()); }

void theme_reload() {
    const ThemeDef &t = *theme_def(g_settings.theme());
    g_theme = {lv_color_hex(t.bg),     lv_color_hex(t.fg),   lv_color_hex(t.muted),
               lv_color_hex(t.accent), lv_color_hex(t.heading), lv_color_hex(t.paper),
               lv_color_hex(t.ink)};
}

}  // namespace dictapp
