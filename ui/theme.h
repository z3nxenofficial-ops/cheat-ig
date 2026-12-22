#pragma once
#include <imgui.h>
namespace RobRunUI::Theme {
inline constexpr float Scale=.80f;
inline constexpr float Width=1128,Height=654,Sidebar=221,Header=96;
inline constexpr float CardWidth=412,ColumnGap=20,ContentPadding=24,CardGap=16;
inline constexpr ImVec4 Accent{185.f/255,1,54.f/255,1};
inline constexpr ImU32 Background=IM_COL32(20,24,29,255);
inline constexpr ImU32 Chrome=IM_COL32(27,32,37,255);
inline constexpr ImU32 HeaderBackground=IM_COL32(18,21,24,255);
inline constexpr ImU32 SidebarTop=IM_COL32(18,21,24,247);
inline constexpr ImU32 SidebarBottom=IM_COL32(17,20,23,244);
inline constexpr ImU32 Card=IM_COL32(23,28,31,242);
inline constexpr float CardRounding=5,CardContentTop=58,CardBottomPadding=18;
inline constexpr ImU32 CardSeparator=IM_COL32(141,161,151,23);
inline constexpr ImU32 Control=IM_COL32(36,42,47,255);
inline constexpr ImU32 Hover=IM_COL32(44,50,56,255);
inline constexpr ImU32 Text=IM_COL32(241,243,244,255);
inline constexpr ImU32 Muted=IM_COL32(161,170,168,255);
inline constexpr ImU32 CardHeading=IM_COL32(186,199,189,255);
inline constexpr ImU32 SliderTrack=IM_COL32(43,50,56,255);
inline constexpr ImU32 Dim=IM_COL32(112,125,134,255);
inline constexpr ImU32 Lime=IM_COL32(185,255,54,255);
inline constexpr ImU32 Border=IM_COL32(54,61,67,255);
inline constexpr const char* AimIcon="\xEF\x80\x82";
inline constexpr const char* VisualsIcon="\xEF\x80\x85";
inline constexpr const char* MiscIcon="\xEF\x80\x84";
}
