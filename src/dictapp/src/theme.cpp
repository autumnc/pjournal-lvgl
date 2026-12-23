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
    {"monokai", "Monokai", 0x272822, 0xf8f8f2, 0x75715e, 0xf92672, 0xa6e22e, 0x30312a, 0xe6e6df},
    {"onedark", "One Dark", 0x282c34, 0xabb2bf, 0x6c7380, 0x61afef, 0x61afef, 0x2f343f, 0x9da5b4},
    {"dark_plus", "Dark+", 0x1e1e1e, 0xd4d4d4, 0x858585, 0x569cd6, 0x569cd6, 0x252526, 0xcccccc},
    {"tokyo_night", "Tokyo Night", 0x1a1b26, 0xc0caf5, 0x6c7396, 0x7aa2f7, 0x7aa2f7, 0x24283b, 0xb4beed},
    {"nightfox", "Nightfox", 0x192330, 0xcdcecf, 0x738091, 0x719cd6, 0x86abdc, 0x212e3f, 0xaeafb0},
    {"dayfox", "Dayfox", 0xf6f2ee, 0x3d2b5a, 0x837a72, 0x2848a9, 0x4863b6, 0xf6f2ee, 0x3d2b5a},
    {"dawnfox", "Dawnfox", 0xfaf4ed, 0x575279, 0x9893a5, 0x286983, 0x2d81a3, 0xfaf4ed, 0x575279},
    {"duskfox", "Duskfox", 0x232136, 0xe0def4, 0x817c9c, 0x569fba, 0x65b1cd, 0x2d2a45, 0xcdcbe0},
    {"nordfox", "Nordfox", 0x2e3440, 0xcdcecf, 0x60728a, 0x81a1c1, 0x8cafd2, 0x39404f, 0xabb1bb},
    {"terafox", "Terafox", 0x152528, 0xe6eaea, 0x6d7f8b, 0x5a93aa, 0x73a3b7, 0x1d3337, 0xcbd9d8},
    {"carbonfox", "Carbonfox", 0x161616, 0xf2f4f8, 0x6e6f70, 0x78a9ff, 0x8cb6ff, 0x252525, 0xb8b9bc},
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
