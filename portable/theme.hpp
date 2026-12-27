#pragma once

namespace opentaskman::gui {

enum class Theme { system, light, dark };

constexpr bool use_dark_theme(Theme theme, bool system_dark)
{
    return theme == Theme::dark || (theme == Theme::system && system_dark);
}

inline bool dark_theme = false; // GUI thread only

constexpr unsigned theme_color(unsigned rgb, bool dark, bool ink = false)
{
    if (!dark)
        return rgb;
    switch (rgb) {
    case 0xffffff: return ink ? rgb : 0x202124;
    case 0x151515: return 0xeeeeee;
    case 0x666666: return ink ? 0xbfc3c8 : 0x777b80;
    case 0x204889: return 0x9ac4ff;
    case 0x386d9d: return 0xa2c8ee;
    case 0xb12b21: return 0xff8278;
    case 0x507487: case 0x546878: return 0xb1bbca;
    case 0xb0b0b0: return ink ? 0x858991 : 0x595c61;
    case 0xdbe9f6: case 0xc9d9e7: case 0xf0f7fa: case 0xf0f4fa: return 0x303f51;
    case 0xfff0f7: return 0x493544;
    case 0xfafafa: case 0xf4f4f4: case 0xf7f7f7: return 0x212327;
    case 0xe7e7e7: case 0xeaeaea: case 0xeeeeee: return 0x36393f;
    case 0xdcdcdc: case 0xe5e5e5: case 0xf0f0f0: case 0xe4e4e4: return 0x2b2d31;
    case 0xe0e0e0: return ink ? rgb : 0x303237;
    case 0xc0c0c0: case 0xcccccc: case 0xd0d0d0: return 0x44474d;
    case 0x929292: case 0x959595: case 0xa0a0a0: case 0xa5a5a5:
    case 0xa6a6a6: case 0x858585: case 0xadadad: case 0xbdbdbd: return ink ? 0xaeb1b9 : 0x60646b;
    default: return rgb;
    }
}

} // namespace opentaskman::gui
