// Phosphor Icons web v2.1.2, MIT; see assets/phosphor/LICENSE.
#pragma once
namespace RobRunUI::NavigationIcons {
struct Glyph {unsigned codepoint;const char* text;};
inline constexpr Glyph General{0xE1D8,"\xEE\x87\x98"}; // crosshair-simple
inline constexpr Glyph Visuals{0xE6A2,"\xEE\x9A\xA2"}; // sparkle
inline constexpr Glyph Triggerbot{0xE7C8,"\xEE\x9F\x88"}; // cursor-click
inline constexpr Glyph Players{0xE4D6,"\xEE\x93\x96"}; // users
inline constexpr Glyph World{0xE288,"\xEE\x8A\x88"}; // globe
inline constexpr Glyph Items{0xE390,"\xEE\x8E\x90"}; // package
inline constexpr Glyph Skins{0xE6F0,"\xEE\x9B\xB0"}; // paint-brush
inline constexpr Glyph Settings{0xE272,"\xEE\x89\xB2"}; // gear-six
inline constexpr Glyph Configs{0xE256,"\xEE\x89\x96"}; // folder-open
inline constexpr Glyph CaretDown{0xE136,"\xEE\x84\xB6"}; // caret-down
inline constexpr Glyph Warning{0xE4E0,"\xEE\x93\xA0"}; // warning
inline constexpr Glyph All[]{General,Visuals,Triggerbot,Players,World,Items,Skins,Settings,Configs,CaretDown,Warning};
}
