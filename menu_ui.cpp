#ifndef NOMINMAX
#define NOMINMAX
#endif
#define IMGUI_DEFINE_MATH_OPERATORS
#include "menu_ui.h"
#include "rr_module.h"
#include "menu_profiles.h"
#include <imgui_internal.h>
#include "ui/theme.h"
#include "ui/menu_backdrop.h"
#include "ui/assets/navigation_icons.h"
#include "ui/assets/phosphor/phosphor_bold_data.h"
#include "ui/assets/robrun_brand_svg.h"
#include <Windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#pragma warning(push)
#pragma warning(disable: 4244 4456 4702 4996)
#include "ui/nanosvg/nanosvg.h"
#include "ui/nanosvg/nanosvgrast.h"
#pragma warning(pop)
#include "ui/brand_image.h"
#include "ui/player_preview.h"
#include "ui/weapon_image.h"
#include "rr_weapon.h"
#include "rr_hitgroups.h"
#include "rr_cargo_filter.h"
#include "ui/cargo_image.h"
#include "rr_world_mesh.h"

namespace RRMenu {
namespace {
namespace T=RobRunUI::Theme;
namespace Icons=RobRunUI::NavigationIcons;
using Microsoft::WRL::ComPtr;
enum Page {Players,Labels,Loot,Aim,Radar,Colors,Settings,Configs,Silent,Cameras,AutoLoot,CargoBags,CargoConfig,Skins,Chams,Camera};
ImFont *body=nullptr,*medium=nullptr,*heading=nullptr,*skinBold=nullptr,*icons=nullptr,*optionIcons=nullptr,*labelFont=nullptr;
ComPtr<ID3D11ShaderResourceView> brand;
ComPtr<ID3D11ShaderResourceView> previewWeapons;
ComPtr<ID3D11ShaderResourceView> cargoAtlas;
ComPtr<ID3D11ShaderResourceView> itemAtlas;
ComPtr<ID3D11ShaderResourceView> skinAtlas;
RobRunUI::PlayerPreview::State preview;
struct Motion {float hover=0,value=0;bool initialized=false;};
std::unordered_map<ImGuiID,Motion> motion;
bool reducedMotion=false;
struct PopupMotion {float value=0,velocity=0,height=340;int frame=-2;};
std::unordered_map<ImGuiID,PopupMotion> popupMotion;
float PopupProgress(ImGuiID id){
    auto& state=popupMotion[id];const int frame=ImGui::GetFrameCount();
    if(state.frame<frame-1)state.value=state.velocity=0;
    state.frame=frame;
    if(reducedMotion)return state.value=1;
    const float dt=std::clamp(ImGui::GetIO().DeltaTime,.0005f,.033f)*.5f;
    for(int i=0;i<2;++i){state.velocity+=(145*(1-state.value)-17.5f*state.velocity)*dt;state.value+=state.velocity*dt;}
    if(std::abs(state.value-1)<.0005f&&std::abs(state.velocity)<.005f){state.value=1;state.velocity=0;}
    return state.value;
}
float PopupFade(float progress){const float t=ImSaturate(progress/.75f);return t*t*(3-2*t);}
int current=Players,target=Players;
float pageOpacity=1,indicatorX=0,indicatorW=0;
int indicatorFamily=-1;
bool binding=false,bindArmed=false,effects=true;
bool bindSilent=false;
std::array<bool,3> expanded{true,true,true};
std::array<float,3> unfold{1,1,1};

#ifdef RR_MENU_TESTS
struct Bounds {ImVec2 min,max;};
std::unordered_map<std::string,Bounds> testBounds;
void Remember(const char* key){testBounds[key]={ImGui::GetItemRectMin(),ImGui::GetItemRectMax()};}
#else
void Remember(const char*){}
#endif
float Damp(float from,float to,float speed=16){
    if(reducedMotion)return to;
    const float next=to+(from-to)*std::exp(-speed*std::min(ImGui::GetIO().DeltaTime,.05f));
    return std::abs(next-to)<.001f?to:next;
}
Motion& Animate(ImGuiID id,bool selected=false){
    auto& state=motion[id];
    if(!state.initialized){state.value=selected?1.f:0.f;state.initialized=true;}
    state.value=Damp(state.value,selected?1.f:0.f);
    state.hover=Damp(state.hover,ImGui::IsItemHovered()?1.f:0.f);
    if(ImGui::IsItemHovered())ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return state;
}
ImU32 Tint(ImU32 c,float opacity=1){auto v=ImGui::ColorConvertU32ToFloat4(c);v.w*=opacity;return ImGui::GetColorU32(v);}
ImU32 Mix(ImU32 a,ImU32 b,float value){return ImGui::GetColorU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a),ImGui::ColorConvertU32ToFloat4(b),value));}
ImVec2 TextSize(const char* label,float size=18,ImFont* font=nullptr,float wrap=0){
    if(!font)font=medium;const float scale=ImGui::GetIO().DisplayFramebufferScale.x;
    const float density=font->CurrentRasterizerDensity;font->CurrentRasterizerDensity=1;
    const auto measured=font->CalcTextSizeA(ImGui::GetRoundedFontSize(size*scale),FLT_MAX,wrap*scale,label);
    font->CurrentRasterizerDensity=density;return measured/scale;
}
void Text(ImDrawList* draw,ImVec2 p,const char* label,ImU32 color=T::Text,float size=18,ImFont* font=nullptr,float wrap=0){
    if(!font)font=medium;if(!label||!*label)return;
    const float scale=ImGui::GetIO().DisplayFramebufferScale.x;const auto clip=draw->_CmdHeader.ClipRect;
    const ImVec4 pixels{clip.x*scale,clip.y*scale,clip.z*scale,clip.w*scale};
    const int first=draw->VtxBuffer.Size,command=ImMax(0,draw->CmdBuffer.Size-1);
    const float density=font->CurrentRasterizerDensity;font->CurrentRasterizerDensity=1;
    draw->_CmdHeader.ClipRect=pixels;
    draw->AddText(font,ImGui::GetRoundedFontSize(size*scale),p*scale,Tint(color),label,nullptr,wrap*scale,&pixels);
    draw->_CmdHeader.ClipRect=clip;
    for(int i=command;i<draw->CmdBuffer.Size;++i)draw->CmdBuffer[i].ClipRect=clip;
    for(int i=first;i<draw->VtxBuffer.Size;++i)draw->VtxBuffer[i].pos/=scale;
    font->CurrentRasterizerDensity=density;
}
float SidebarTextY(const char* label,float center){
    auto* baked=medium->GetFontBaked(16);const auto* glyph=baked?baked->FindGlyph(ImWchar(*label)):nullptr;
    return center-(glyph?(glyph->Y0+glyph->Y1)*.5f:8.f);
}
void Icon(ImDrawList* draw,const Icons::Glyph& icon,ImVec2 center,float size,ImU32 color){
    const float scale=ImGui::GetIO().DisplayFramebufferScale.x;
    auto* baked=icons->GetFontBaked(ImGui::GetRoundedFontSize(size*scale),1.f);
    const auto* glyph=baked?baked->FindGlyphNoFallback(ImWchar(icon.codepoint)):nullptr;
    if(glyph)Text(draw,ImFloor(center*scale-ImVec2{(glyph->X0+glyph->X1)*.5f,(glyph->Y0+glyph->Y1)*.5f}+ImVec2{.5f,.5f})/scale,icon.text,color,size,icons);
}
void OptionIcon(ImDrawList* draw,ImWchar code,const char* text,ImVec2 center,float size,ImU32 color,float angle=0){
    const float scale=ImGui::GetIO().DisplayFramebufferScale.x;
    auto* baked=optionIcons->GetFontBaked(ImGui::GetRoundedFontSize(size*scale),1.f);
    const auto* glyph=baked?baked->FindGlyphNoFallback(code):nullptr;if(!glyph)return;
    const int first=draw->VtxBuffer.Size;
    Text(draw,center-ImVec2{(glyph->X0+glyph->X1)*.5f,(glyph->Y0+glyph->Y1)*.5f}/scale,text,color,size,optionIcons);
    if(angle!=0)for(int i=first;i<draw->VtxBuffer.Size;++i){const auto point=draw->VtxBuffer[i].pos-center;draw->VtxBuffer[i].pos=center+ImVec2{point.x*std::cos(angle)-point.y*std::sin(angle),point.x*std::sin(angle)+point.y*std::cos(angle)};}
}
void Focus(ImVec2 min,ImVec2 max,float rounding=3){
    if(ImGui::IsItemFocused()&&ImGui::GetIO().NavVisible)
        ImGui::GetWindowDrawList()->AddRect(min-ImVec2{2,2},max+ImVec2{2,2},Tint(T::Lime),rounding,1.f,ImDrawFlags_None);
}

void Select(int page){
    if(page==Loot)page=Radar; // Retired World Loot entry; preserve remaining page IDs.
    if(page==Labels)page=Players; // Labels are configured directly from ESP rows.
    if(page==Chams)page=Players; // Chams and Vehicle chams are configured directly from ESP rows.
    if(page==target)return;
    target=page;binding=bindArmed=false;
    ImGui::ClosePopupsOverWindow(nullptr,true);ImGui::ClearActiveID();
    if(reducedMotion){current=target;pageOpacity=1;}
}
void Checkbox(ImDrawList* draw,ImVec2 p,Motion& state){
    draw->AddRectFilled(p,p+ImVec2{20,20},Mix(Mix(T::Control,T::Hover,state.hover),T::Lime,state.value),3);
    if(state.value>.001f)ImGui::RenderCheckMark(draw,p+ImVec2{3.5f,3.5f},Tint(IM_COL32(36,53,21,255),state.value),13);
}
void Toggle(const char* label,int& value,const char* key,bool inverted=false){
    const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    const auto id=ImGui::GetID(key);
    if(ImGui::InvisibleButton(key,{width,26},ImGuiButtonFlags_EnableNav))br_config_set(br_get(),key,!value);
    Remember(key);auto& state=Animate(id,(value!=0)!=inverted);auto* draw=ImGui::GetWindowDrawList();
    Checkbox(draw,p+ImVec2{width-20,0},state);Text(draw,p+ImVec2{0,1},label,Mix(T::Muted,T::Text,std::max(state.value,state.hover)));
    Focus(p,p+ImVec2{width,24});

}
void LocalToggle(const char* label,bool& value){
    const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;const auto id=ImGui::GetID(label);
    if(ImGui::InvisibleButton(label,{width,26},ImGuiButtonFlags_EnableNav))value=!value;
    Remember(label);auto& state=Animate(id,value);auto* draw=ImGui::GetWindowDrawList();
    Checkbox(draw,p+ImVec2{width-20,0},state);Text(draw,p+ImVec2{0,1},label,Mix(T::Muted,T::Text,std::max(state.value,state.hover)));Focus(p,p+ImVec2{width,24});
}
void Slider(const char* label,int& value,const char* key,int lo,int hi,int divisor=1,const char* unit="",int decimals=0){
    ImGui::PushID(key);const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    float displayed=float(value)/divisor;const float low=float(lo)/divisor,high=float(hi)/divisor;
    ImGui::SetCursorScreenPos(p+ImVec2{width-90,0});ImGui::SetNextItemWidth(90);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{0,0});
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImVec4{});
    const bool editing=ImGui::TempInputIsActive(ImGui::GetID("##value"));
    ImGui::PushStyleColor(ImGuiCol_Text,editing?ImGui::ColorConvertU32ToFloat4(T::Muted):ImVec4{});
    char format[48];std::snprintf(format,sizeof(format),"%%.%df%s",decimals,unit);
    if(ImGui::DragFloat("##value",&displayed,(high-low)/500,low,high,format,ImGuiSliderFlags_AlwaysClamp))
        br_config_set(br_get(),key,int(std::round(displayed*divisor)));
    Remember((std::string(key)+".value").c_str());ImGui::PopStyleColor(2);ImGui::PopStyleVar();
    const bool valueBusy=ImGui::IsItemHovered()||ImGui::IsItemActive();
    ImGui::SetCursorScreenPos(p+ImVec2{0,20});
    ImGui::InvisibleButton("##track",{width,16},ImGuiButtonFlags_EnableNav);Remember(key);
    if(ImGui::IsItemActive()&&ImGui::IsMouseDown(0))
        br_config_set(br_get(),key,lo+int(std::round(ImSaturate((ImGui::GetIO().MousePos.x-p.x)/width)*(hi-lo))));
    if(ImGui::IsItemFocused()){
        const int step=std::max(1,int(divisor/std::pow(10.f,decimals)));
        if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))br_config_set(br_get(),key,value-step);
        if(ImGui::IsKeyPressed(ImGuiKey_RightArrow))br_config_set(br_get(),key,value+step);
    }
    auto& state=motion[ImGui::GetID("##motion")];const float fraction=float(value-lo)/float(hi-lo);
    state.value=state.initialized?Damp(state.value,fraction,24):fraction;state.initialized=true;
    state.hover=Damp(state.hover,valueBusy||ImGui::IsItemHovered()?1.f:0.f);
    if(ImGui::IsItemHovered())ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    auto* draw=ImGui::GetWindowDrawList();Text(draw,p,label,Mix(T::Muted,T::Text,state.hover));
    if(!ImGui::TempInputIsActive(ImGui::GetID("##value"))){
        char number[64];std::snprintf(number,sizeof(number),format,float(value)/divisor);
        Text(draw,p+ImVec2{width-TextSize(number).x,0},number,Mix(T::Muted,T::Text,state.hover));
    }
    const auto a=p+ImVec2{0,24},b=a+ImVec2{width,8};draw->AddRectFilled(a,b,Tint(T::SliderTrack),4);
    const float fill=width*state.value;if(fill>.5f){
        const int first=draw->VtxBuffer.Size;const auto end=a+ImVec2{fill,8};draw->AddRectFilled(a,end,Tint(IM_COL32_WHITE),std::min(4.f,fill*.5f));
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw,first,draw->VtxBuffer.Size,a,end,IM_COL32(124,172,67,255),T::Lime);
    }
    Focus(p+ImVec2{0,20},p+ImVec2{width,36});
    ImGui::SetCursorScreenPos(p+ImVec2{0,44});ImGui::Dummy({width,0});ImGui::PopID();
}
bool Button(const char* label,ImVec2 size,const char* key=nullptr,bool danger=false,float fontSize=16){
    const auto p=ImGui::GetCursorScreenPos();if(size.x<=0)size.x=ImGui::GetContentRegionAvail().x;
    const char* id=key?key:label;const bool clicked=ImGui::InvisibleButton(id,size,ImGuiButtonFlags_EnableNav);Remember(id);
    auto& state=Animate(ImGui::GetID(id));auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(p,p+size,Mix(T::Control,danger?IM_COL32(85,40,43,255):T::Hover,state.hover),4);
    const auto textSize=TextSize(label,fontSize);
    Text(draw,p+(size-textSize)*.5f,label,danger?IM_COL32(255,155,159,255):T::Text,fontSize);Focus(p,p+size);return clicked;
}
#include "ui/color_picker.h"
void Color(const char* label,BR_Config& config,int index){
    ImGui::PushID(index);const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    Text(ImGui::GetWindowDrawList(),p+ImVec2{0,1},label,T::Muted);
    ColorSwatch(label,config,index,p+ImVec2{width-18,2});
    ImGui::SetCursorScreenPos(p+ImVec2{0,34});ImGui::Dummy({width,0});ImGui::PopID();
}
void ColorPairHeading(){
    const auto p=ImGui::GetCursorScreenPos();const float w=ImGui::GetContentRegionAvail().x;
    auto* draw=ImGui::GetWindowDrawList();
    Text(draw,p+ImVec2{w-158,2},"Visible",T::Dim,13);
    Text(draw,p+ImVec2{w-76,2},"Occluded",T::Dim,13);
    ImGui::Dummy({w,27});
}
void ColorPair(const char* label,BR_Config& config,int index){
    const auto p=ImGui::GetCursorScreenPos();const float w=ImGui::GetContentRegionAvail().x;
    Text(ImGui::GetWindowDrawList(),p+ImVec2{0,3},label,T::Muted);
    for(int side=0;side<2;++side){
        const int colorIndex=side?br_color_hidden_index(index):index;ImGui::PushID(colorIndex);
        ColorSwatch(label,config,colorIndex,p+ImVec2{w-140+side*82.f,2});ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(p+ImVec2{0,34});ImGui::Dummy({w,0});
}
std::array<float,2> bottoms{};
ImVec2 contentOrigin;
void BeginCard(int column,const char* title,float height,float width=T::CardWidth){
    ImGui::SetCursorScreenPos(contentOrigin+ImVec2{T::ContentPadding+(T::CardWidth+T::ColumnGap)*column,bottoms[column]});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{20,18});ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,T::CardRounding);
    ImGui::BeginChild(title,{width,height},ImGuiChildFlags_AlwaysUseWindowPadding,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);auto* draw=ImGui::GetWindowDrawList();const auto p=ImGui::GetWindowPos();
    Text(draw,p+ImVec2{20,18},title,T::CardHeading);
    draw->AddLine(p+ImVec2{20,44},p+ImVec2{width-20,44},Tint(T::CardSeparator));
    const float length=TextSize(title).x;
    draw->AddRectFilled(p+ImVec2{20,43.25f},p+ImVec2{20+length,44.75f},Tint(T::Lime,.64f),.75f);
    ImGui::SetCursorPosY(T::CardContentTop);
}
void EndCard(int column){const float height=ImGui::GetWindowSize().y;ImGui::EndChild();bottoms[column]+=height+T::CardGap;}
constexpr float ColorRowPitch=36,ColorSwatchSize=22,ColorPairGap=36,ColorSectionPitch=28,ColorSectionGap=16,ColorColumnGap=56,ColorLabelSize=16,ColorCaptionSize=14;
// Rows advance by exactly their pitch: ImGui adds ItemSpacing.y after every item, and resets the cursor x
// after each one, so the Colors helpers take their column edges explicitly.
void ColorAdvance(ImVec2 from,float pitch,float width){
    ImGui::SetCursorScreenPos(from+ImVec2{0,pitch-ImGui::GetStyle().ItemSpacing.y});ImGui::Dummy({width,0});
}
// Centre of the Visible (side 0) or Occluded (side 1) swatch column. The Occluded caption is wider
// than a swatch, so the pair is inset far enough for that caption to stay inside the column.
float PairCentre(float right,int side){
    const float occluded=right-std::max(ColorSwatchSize,TextSize("Occluded",ColorCaptionSize).x)*.5f;
    return occluded-(1-side)*(ColorSwatchSize+ColorPairGap);
}
void ColorSection(const char* title,float left,float right,bool pairHeader,const char* note=nullptr){
    const ImVec2 p{left,ImGui::GetCursorScreenPos().y};auto* draw=ImGui::GetWindowDrawList();
    Text(draw,p,title,T::Dim,ColorCaptionSize,medium);
    if(pairHeader){
        const char* names[]={"Visible","Occluded"};
        for(int side=0;side<2;++side)
            Text(draw,ImVec2{PairCentre(right,side)-TextSize(names[side],ColorCaptionSize).x*.5f,p.y},names[side],T::Dim,ColorCaptionSize);
    }else if(note)Text(draw,ImVec2{right-TextSize(note,ColorCaptionSize).x,p.y},note,T::Dim,ColorCaptionSize);
    ColorAdvance(p,ColorSectionPitch,right-left);
}
void ColorGap(float left,float right){ColorAdvance({left,ImGui::GetCursorScreenPos().y},ColorSectionGap,right-left);}
void ColorRow(const char* label,BR_Config& config,int index,bool pair,float left,float right){
    const ImVec2 p{left,ImGui::GetCursorScreenPos().y};
    Text(ImGui::GetWindowDrawList(),p+ImVec2{0,(ColorSwatchSize-ColorLabelSize)*.5f},label,T::Muted,ColorLabelSize);
    for(int side=0;side<(pair?2:1);++side){
        const int colorIndex=side?br_color_hidden_index(index):index;
        const float x=pair?PairCentre(right,side)-ColorSwatchSize*.5f:right-ColorSwatchSize;
        ImGui::PushID(colorIndex);ColorSwatch(label,config,colorIndex,ImVec2{x,p.y},ColorSwatchSize,5);ImGui::PopID();
    }
    ColorAdvance(p,ColorRowPitch,right-left);
}
void KeyName(int key,char* keyName,size_t size){
    if(!key)std::snprintf(keyName,size,"None");
    else if(key==VK_LBUTTON)std::snprintf(keyName,size,"Mouse 1");
    else if(key==VK_RBUTTON)std::snprintf(keyName,size,"Mouse 2");
    else if(key==VK_MBUTTON)std::snprintf(keyName,size,"Mouse 3");
    else if(key==VK_XBUTTON1||key==VK_XBUTTON2)std::snprintf(keyName,size,"Mouse %d",key-VK_XBUTTON1+4);
    else if(!GetKeyNameTextA(LONG(MapVirtualKeyA(key,MAPVK_VK_TO_VSC)<<16),keyName,int(size)))std::snprintf(keyName,size,"VK %d",key);
}
void ActivationRow(BR_Config& c,bool silent);
void TargetRegions(BR_Config& c,bool silent){
    const char* labels[]={"Head","Body","Arms","Hands & fingers","Legs","Feet & toes"};
    const char* suffix[]={"head","body","arms","hands","legs","feet"};
    const char* prefix=silent?"mb_":"aa_";
    int& regions=silent?c.mb_regions:c.aa_regions;int& bone=silent?c.mb_bone:c.aa_bone;
    int* weights[]={silent?&c.mb_weight_head:&c.aa_weight_head,silent?&c.mb_weight_body:&c.aa_weight_body,
        silent?&c.mb_weight_arms:&c.aa_weight_arms,silent?&c.mb_weight_hands:&c.aa_weight_hands,
        silent?&c.mb_weight_legs:&c.aa_weight_legs,silent?&c.mb_weight_feet:&c.aa_weight_feet};
    unsigned mask=regions?(unsigned)regions:rr_hg_legacy_mask(bone);
    const auto setWeights=[&](const int values[RR_HG_COUNT]){for(int i=0;i<RR_HG_COUNT;++i){
        const auto key=std::string(prefix)+"weight_"+suffix[i];br_config_set(&c,key.c_str(),values[i]);}};
    const auto p=ImGui::GetCursorScreenPos();const float available=ImGui::GetContentRegionAvail().x,fieldWidth=available;
    Text(ImGui::GetWindowDrawList(),p,"Target group",T::Muted);
    ImGui::SetCursorScreenPos(p+ImVec2{0,24});
    ImGui::PushID(silent?"silent-regions":"aim-regions");
    const auto field=ImGui::GetCursorScreenPos();const bool clicked=ImGui::InvisibleButton("##field",{fieldWidth,31},ImGuiButtonFlags_EnableNav);
    Remember(silent?"mb_bone":"aa_bone");Remember(silent?"mb_regions":"aa_regions");
    if(clicked)ImGui::OpenPopup("##regions");
    const bool open=ImGui::IsPopupOpen("##regions");auto& state=Animate(ImGui::GetID("##field"),open);
    std::string summary=mask?"":"Auto bone";int shown=0,total=rr_hg_count(mask);
    for(int i=0;i<RR_HG_COUNT;++i)if(mask&(1u<<i)){
        const auto next=summary+(summary.empty()?"":", ")+labels[i];
        if(TextSize(next.c_str(),16).x>fieldWidth-65&&shown){summary+=" +"+std::to_string(total-shown);break;}
        summary=next;++shown;
    }
    auto* draw=ImGui::GetWindowDrawList();draw->AddRectFilled(field,field+ImVec2{fieldWidth,31},Mix(T::Control,T::Hover,state.hover),3);
    draw->PushClipRect(field,field+ImVec2{fieldWidth-33,31},true);
    Text(draw,field+ImVec2{14,6},summary.c_str(),T::Text,16);draw->PopClipRect();
    const int arrowStart=draw->VtxBuffer.Size;
    Text(draw,field+ImVec2{fieldWidth-27,9},"\xEF\x80\x86",T::Muted,13,optionIcons);
    if(open)for(int i=arrowStart;i<draw->VtxBuffer.Size;++i)draw->VtxBuffer[i].pos.y=field.y*2+31-draw->VtxBuffer[i].pos.y;
    Focus(field,field+ImVec2{fieldWidth,31});
    if(open){
        const float popupWidth=fieldWidth,height=6*29+8;
        const auto* viewport=ImGui::GetMainViewport();const auto low=viewport->WorkPos+ImVec2{8,8};
        const auto high=viewport->WorkPos+viewport->WorkSize-ImVec2{popupWidth+8,height+8};
        ImGui::SetNextWindowPos({std::clamp(field.x,low.x,high.x),std::clamp(field.y+35,low.y,high.y)});
        ImGui::SetNextWindowSize({popupWidth,height});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{4,4});ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,3);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize,3);ImGui::PushStyleColor(ImGuiCol_PopupBg,T::Control);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,ImVec4{});
        if(ImGui::BeginPopup("##regions",ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings)){
            const auto row=[&](const char* label,const char* key,bool selected){
                const auto at=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
                const bool pressed=ImGui::InvisibleButton(key,{width,29},ImGuiButtonFlags_EnableNav);Remember(key);
                auto& item=Animate(ImGui::GetID(key),selected);auto* list=ImGui::GetWindowDrawList();
                if(selected||item.hover>.001f)list->AddRectFilled(at,at+ImVec2{width,29},Mix(T::Control,T::Hover,std::max(item.value,item.hover)),3);
                if(selected)list->AddCircleFilled(at+ImVec2{12,14.5f},1.75f,Tint(T::Lime),12);
                Text(list,at+ImVec2{24,6},label,selected?T::Lime:T::Muted,16);Focus(at,at+ImVec2{width,29});return pressed;
            };
            const auto autoKey=std::string(prefix)+"region.auto";
            if(row("Auto bone",autoKey.c_str(),!mask)){
                br_config_set(&c,(std::string(prefix)+"regions").c_str(),0);
                br_config_set(&c,(std::string(prefix)+"bone").c_str(),BR_AIM_AUTO_BONE);mask=0;
            }
            for(int i=0;i<RR_HG_COUNT;++i){const auto key=std::string(prefix)+"region."+suffix[i];
                if(row(labels[i],key.c_str(),(mask&(1u<<i))!=0)){
                    int values[RR_HG_COUNT],raw[RR_HG_COUNT];for(int j=0;j<RR_HG_COUNT;++j)raw[j]=*weights[j];
                    rr_hg_percent(mask,raw,values);const unsigned next=mask^(1u<<i);
                    if(next&(1u<<i))rr_hg_adjust(next,values,i,100/rr_hg_count(next));
                    else rr_hg_percent(next,raw,values);
                    mask=next;br_config_set(&c,(std::string(prefix)+"regions").c_str(),(int)mask);
                    if(!mask)br_config_set(&c,(std::string(prefix)+"bone").c_str(),BR_AIM_AUTO_BONE);
                    setWeights(values);
                }
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleColor(2);ImGui::PopStyleVar(5);
    }
    ImGui::SetCursorScreenPos(p+ImVec2{0,64});ImGui::Dummy({available,0});
    if(rr_hg_count(mask)>1){
        Text(ImGui::GetWindowDrawList(),ImGui::GetCursorScreenPos(),"Selection chance - total 100%",T::CardHeading,16);
        ImGui::Dummy({1,25});
        int raw[RR_HG_COUNT],percent[RR_HG_COUNT];for(int i=0;i<RR_HG_COUNT;++i)raw[i]=*weights[i];
        rr_hg_percent(mask,raw,percent);setWeights(percent);
        for(int i=0;i<RR_HG_COUNT;++i)if(mask&(1u<<i)){
            const auto key=std::string(prefix)+"weight_"+suffix[i];const auto label=std::string(labels[i])+" chance";
            const int before=*weights[i];Slider(label.c_str(),*weights[i],key.c_str(),0,100,1,"%%");
            if(*weights[i]!=before){rr_hg_adjust(mask,percent,i,*weights[i]);setWeights(percent);}
        }
        int& interval=silent?c.mb_bone_interval:c.aa_bone_interval;
        Slider("Switch interval",interval,(std::string(prefix)+"bone_interval").c_str(),80,1000,1," ms");
    }
    ImGui::PopID();
}
void AimControls(BR_Config& c,bool silent){
    BeginCard(0,silent?"Silent aim":"Aimbot",210);
#define TOGGLE(label,field) Toggle(label,c.field,#field)
    if(silent){ActivationRow(c,true);TOGGLE("Visible only",mb_los_on);TOGGLE("Closest target first",mb_closest_first);}
    else{
        ActivationRow(c,false);
        TOGGLE("Visible only",aa_los_on);
        TOGGLE("Closest target first",aa_closest_first);
    }
    if(silent){TOGGLE("Target line",mb_target_line);}else{TOGGLE("Target line",aa_target_line);}
    EndCard(0);
    BeginCard(0,"Target filters",296);
    if(silent){
        TOGGLE("Ignore downed",mb_ignore_downed);TOGGLE("Ignore civilians & citizens",mb_ignore_civilians);TOGGLE("Ignore police",mb_ignore_police);
        Toggle("Ignore clan members",c.mb_target_clan,"mb_target_clan",true);
        Toggle("Ignore police coworkers",c.mb_target_police,"mb_target_police",true);
        TOGGLE("Ignore team members",mb_ignore_team);TOGGLE("Ignore party members",mb_ignore_party);
    }else{
        TOGGLE("Ignore downed",aa_ignore_downed);TOGGLE("Ignore civilians & citizens",aa_ignore_civilians);TOGGLE("Ignore police",aa_ignore_police);
        Toggle("Ignore clan members",c.aa_target_clan,"aa_target_clan",true);
        Toggle("Ignore police coworkers",c.aa_target_police,"aa_target_police",true);
        TOGGLE("Ignore team members",aa_ignore_team);TOGGLE("Ignore party members",aa_ignore_party);
    }
    EndCard(0);
    const int regions=silent?c.mb_regions:c.aa_regions,bone=silent?c.mb_bone:c.aa_bone;
    const int selected=rr_hg_count(regions?(unsigned)regions:rr_hg_legacy_mask(bone));
    const float weightHeight=selected>1?81.f+selected*50.f:0.f;
    BeginCard(1,"Control",(silent?268.f:276.f)+weightHeight);
    TargetRegions(c,silent);
    if(silent){
        Slider("FOV radius",c.mb_fov_px,"mb_fov_px",30,600,1," px");Slider("Aim range",c.mb_dist,"mb_dist",0,1000,1," m");
    }else{
        Slider("FOV radius",c.aa_fov_px,"aa_fov_px",30,600,1," px");
        Slider("Smoothing",c.aa_smooth,"aa_smooth",0,100);
        Slider("Aim range",c.aa_dist,"aa_dist",0,1000,1," m");
    }
    EndCard(1);
}
void Choice(const char* label,int& value,const char* key,const char* choices,float fieldWidth=140,float fieldHeight=28){
    ImGui::PushID(key);const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    Text(ImGui::GetWindowDrawList(),p+ImVec2{0,(fieldHeight-18)*.5f},label,T::Muted,18);
    std::vector<const char*> items;for(auto item=choices;*item;item+=std::strlen(item)+1)items.push_back(item);
    value=std::clamp(value,0,int(items.size())-1);const auto at=p+ImVec2{width-fieldWidth,0};
    ImGui::SetCursorScreenPos(at);
    if(ImGui::InvisibleButton("field",{fieldWidth,fieldHeight},ImGuiButtonFlags_EnableNav))ImGui::OpenPopup("choices");
    const bool open=ImGui::IsPopupOpen("choices");
    Remember(key);auto& state=Animate(ImGui::GetID("field"),open);auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(at,at+ImVec2{fieldWidth,fieldHeight},Mix(T::Control,T::Hover,state.hover),3);
    draw->PushClipRect(at,at+ImVec2{fieldWidth-33,fieldHeight},true);
    Text(draw,at+ImVec2{14,(fieldHeight-16)*.5f},items[value],Mix(IM_COL32(220,225,228,255),T::Text,state.hover),16);draw->PopClipRect();
    const float ease=state.value*state.value*(3-2*state.value);
    OptionIcon(draw,0xF006,"\xEF\x80\x86",at+ImVec2{fieldWidth-20.5f,fieldHeight*.5f},13,Mix(T::Muted,T::Text,state.hover),ease*IM_PI);Focus(at,at+ImVec2{fieldWidth,fieldHeight});
    const float fullHeight=items.size()*29.f+8,height=std::max(8.f,fullHeight*ease);
    const auto* viewport=ImGui::GetMainViewport();const auto low=viewport->WorkPos+ImVec2{8,8};
    const auto high=ImMax(low,viewport->WorkPos+viewport->WorkSize-ImVec2{fieldWidth+8,fullHeight+8});
    ImGui::SetNextWindowPos({std::clamp(at.x,low.x,high.x),std::clamp(at.y+fieldHeight+4,low.y,high.y)});ImGui::SetNextWindowSize({fieldWidth,height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2{4,4});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,5);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*ease);
    ImGui::PushStyleColor(ImGuiCol_PopupBg,IM_COL32(34,39,44,255));
    ImGui::PushStyleColor(ImGuiCol_Header,ImVec4{});ImGui::PushStyleColor(ImGuiCol_HeaderHovered,ImVec4{});ImGui::PushStyleColor(ImGuiCol_HeaderActive,ImVec4{});
    if(ImGui::BeginPopup("choices",ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)){
        ImGui::PushFont(medium,16);
        for(int i=0;i<int(items.size());++i){
            ImGui::PushID(i);const auto row=ImGui::GetCursorScreenPos();const bool selected=value==i;
            if(ImGui::Selectable("##choice",selected,ImGuiSelectableFlags_NoAutoClosePopups,{0,29}))br_config_set(br_get(),key,i);
            if(selected)ImGui::SetItemDefaultFocus();
            Remember((std::string(key)+".choice."+std::to_string(i)).c_str());
            auto& rowState=Animate(ImGui::GetID("##choice"),value==i);auto* list=ImGui::GetWindowDrawList();
            if(value==i)list->AddRectFilled(row,row+ImVec2{fieldWidth-8,29},Mix(IM_COL32(44,52,59,255),IM_COL32(52,60,67,255),rowState.hover),3);
            else if(rowState.hover>.001f)list->AddRectFilled(row,row+ImVec2{fieldWidth-8,29},Tint(IM_COL32(38,45,51,255),rowState.hover),3);
            if(value==i)OptionIcon(list,0xF007,"\xEF\x80\x87",row+ImVec2{14.5f,14.5f},5,T::Lime);
            Text(list,row+ImVec2{24,5.5f},items[i],value==i?T::Lime:Mix(T::Muted,T::Text,rowState.hover),16);
            ImGui::PopID();
        }
        ImGui::PopFont();ImGui::EndPopup();
    }
    ImGui::PopStyleColor(4);ImGui::PopStyleVar(5);ImGui::SetCursorScreenPos(p+ImVec2{0,fieldHeight+8});ImGui::Dummy({width,0});ImGui::PopID();
}

void ActivationRow(BR_Config& c,bool silent){
    const char* key=silent?"mb_on":"aa_on";const char* label=silent?"Enabled":"Aim assist";
    const char* bindKey=silent?"mb_key":"aa_key";const char* modeKey=silent?"mb_bind_mode":"aa_bind_mode";
    int& enabled=silent?c.mb_on:c.aa_on;int& mode=silent?c.mb_bind_mode:c.aa_bind_mode;
    const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    ImGui::PushID(key);const ImRect iconBounds(p+ImVec2{width-52,-2},p+ImVec2{width-28,22});
    const bool clicked=ImGui::InvisibleButton("row",{width,26},ImGuiButtonFlags_EnableNav|ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight);
    Remember(key);const bool iconHovered=ImGui::IsItemHovered()&&iconBounds.Contains(ImGui::GetIO().MousePos);
    const bool wasOpen=ImGui::IsPopupOpen("keybind");
    if(ImGui::IsItemClicked(ImGuiMouseButton_Right)||(clicked&&iconHovered)||(ImGui::IsItemFocused()&&ImGui::IsKeyPressed(ImGuiKey_RightArrow))){
        binding=bindArmed=false;if(wasOpen)ImGui::ClosePopupsOverWindow(ImGui::GetCurrentWindow(),true);else ImGui::OpenPopup("keybind");
    }else if(clicked)br_config_set(&c,key,!enabled);
#ifdef RR_MENU_TESTS
    testBounds[silent?"bind.mb":"bind.aa"]={iconBounds.Min,iconBounds.Max};
#endif
    auto& state=Animate(ImGui::GetID("row"),enabled!=0);auto* draw=ImGui::GetWindowDrawList();
    Checkbox(draw,p+ImVec2{width-20,0},state);Text(draw,p+ImVec2{0,1},label,Mix(T::Muted,T::Text,std::max(state.value,state.hover)),18);
    auto& iconState=motion[ImGui::GetID("bind.icon")];iconState.hover=Damp(iconState.hover,iconHovered||wasOpen?1.f:0.f);
    OptionIcon(draw,0xF003,"\xEF\x80\x83",p+ImVec2{width-40,10},20,Tint(T::Lime,.85f+.15f*iconState.hover));Focus(p,p+ImVec2{width,26});
    const bool open=ImGui::IsPopupOpen("keybind");const float progress=open?PopupProgress(ImGui::GetID("keybind")):0;
    if(!open&&binding&&bindSilent==silent)binding=bindArmed=false;
    const auto* viewport=ImGui::GetMainViewport();const auto low=viewport->WorkPos+ImVec2{8,8};
    const auto high=ImMax(low,viewport->WorkPos+viewport->WorkSize-ImVec2{352,188});
    ImGui::SetNextWindowPos({std::floor(std::clamp(p.x+width-344,low.x,high.x)+.5f),std::floor(std::clamp(p.y+28-(1-progress)*18,low.y,high.y)+.5f)});
    ImGui::SetNextWindowSize({344,180});ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{16,16});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,4);ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*PopupFade(progress));
    if(ImGui::BeginPopup("keybind",ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar)){
        const auto pos=ImGui::GetWindowPos();draw=ImGui::GetWindowDrawList();
        OptionIcon(draw,0xF001,"\xEF\x80\x81",pos+ImVec2{25,25},18,T::Lime);
        Text(draw,pos+ImVec2{44,16},silent?"Silent aim":"Aimbot",T::Text,18);
        draw->AddLine(pos+ImVec2{16,40},pos+ImVec2{328,40},Tint(T::Border));
        ImGui::SetCursorScreenPos(pos+ImVec2{16,54});
        if(silent)Toggle("Draw FOV circle",c.mb_show_fov,"mb_show_fov");else Toggle("Draw FOV circle",c.aa_show_fov,"aa_show_fov");
        ImGui::SetCursorScreenPos(pos+ImVec2{16,86});Choice("Type",mode,modeKey,"Always on\0Hold\0Toggle\0",145,31);
        const ImVec2 at=pos+ImVec2{16,129},size{312,36};ImGui::SetCursorScreenPos(at);
        if(ImGui::InvisibleButton("capture",size,ImGuiButtonFlags_EnableNav)){binding=!(binding&&bindSilent==silent);bindSilent=silent;bindArmed=false;}
        Remember(bindKey);const bool listening=binding&&bindSilent==silent;auto& buttonState=Animate(ImGui::GetID("capture"),listening);
        draw->AddRectFilled(at,at+size,Mix(T::Control,T::Hover,std::max(buttonState.hover,buttonState.value*.6f)),4);
        char name[64]{};KeyName(silent?c.mb_key:c.aa_key,name,sizeof(name));const char* text=listening?"[...]":name;
        const auto measured=TextSize(text,18);const float x=at.x+(size.x-measured.x-29)*.5f;
        OptionIcon(draw,0xF003,"\xEF\x80\x83",{x+10,at.y+18},20,T::Lime);
        Text(draw,{x+29,at.y+(size.y-measured.y)*.5f},text,listening?T::Lime:T::Text,18);Focus(at,at+size);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);ImGui::PopID();ImGui::SetCursorScreenPos(p+ImVec2{0,26});ImGui::Dummy({width,0});
}
enum class PlayerOption {Overlay,Box,Health,Skeleton,Chams,VehicleChams,Name,Weapon,Distance,Armor,Status,CargoMain,CargoBox,CargoName,CargoDistance,CargoIcons,CargoChams};
void CargoOptions(BR_Config& c,PlayerOption option);
void PlayerOptions(BR_Config& c,PlayerOption option){
    switch(option){
    case PlayerOption::Overlay:
        Slider("ESP range",c.max_distance,"max_distance",0,40000,100," m");
        Toggle("Show own character",c.show_self,"show_self");Toggle("Clan members",c.show_clan,"show_clan");Toggle("Police coworkers",c.show_police,"show_police");
        Toggle("Ignore downed",c.esp_ignore_downed,"esp_ignore_downed");
        Toggle("Ignore civilians & citizens",c.esp_ignore_civilians,"esp_ignore_civilians");
        Toggle("Ignore police",c.esp_ignore_police,"esp_ignore_police");
        Toggle("Ignore team members",c.esp_ignore_team,"esp_ignore_team");
        Toggle("Ignore party members",c.esp_ignore_party,"esp_ignore_party");break;
    case PlayerOption::Box:
        Choice("Style",c.esp_box_style,"esp_box_style","Corners\0Full box\0");
        Slider("Box range",c.box_distance,"box_distance",0,200000,100," m");
        Slider("Fill opacity",c.esp_box_fill,"esp_box_fill",0,50,1,"%");
        Slider("Box line width",c.line_w,"line_w",1,4,1," px");
        break;
    case PlayerOption::Health:
        Choice("Display",c.esp_health_style,"esp_health_style","Number\0Bar\0Bar + number\0");
        break;
    case PlayerOption::Skeleton:
        Slider("Skeleton range",c.skel_distance,"skel_distance",0,200000,100," m");
        Slider("Skeleton thickness",c.skel_line_w,"skel_line_w",1,4,1," px");
        break;
    case PlayerOption::Chams:
        Toggle("Apply to players",c.cham_players,"cham_players");
        Slider("Glow strength",c.cham_glow,"cham_glow",100,1500,1,"%");
        Slider("Rim focus",c.cham_rim,"cham_rim",50,800,1,"%");
        Toggle("Through walls",c.cham_through_walls,"cham_through_walls");
        Toggle("Visibility colors",c.visibility_colors,"visibility_colors");
        break;
    case PlayerOption::VehicleChams:
        Slider("Glow strength",c.cham_glow,"cham_glow",100,1500,1,"%");
        Slider("Rim focus",c.cham_rim,"cham_rim",50,800,1,"%");
        Toggle("Through walls",c.cham_through_walls,"cham_through_walls");
        Toggle("Visibility colors",c.visibility_colors,"visibility_colors");
        break;
    case PlayerOption::Name:
        Slider("All label sizes",c.esp_text_scale,"esp_text_scale",75,150,1,"%");
        Slider("Background opacity",c.esp_text_bg,"esp_text_bg",0,100,1,"%");break;
    case PlayerOption::Weapon:
        Slider("Icon size",c.esp_weapon_scale,"esp_weapon_scale",50,150,1,"%");
        break;
    case PlayerOption::Distance:
        Slider("All label sizes",c.esp_text_scale,"esp_text_scale",75,150,1,"%");
        Slider("Background opacity",c.esp_text_bg,"esp_text_bg",0,100,1,"%");break;
    case PlayerOption::Armor:
        Slider("All label sizes",c.esp_text_scale,"esp_text_scale",75,150,1,"%");
        Slider("Background opacity",c.esp_text_bg,"esp_text_bg",0,100,1,"%");break;
    case PlayerOption::Status:
        Toggle("Crouching flag",c.show_crouch,"show_crouch");
        Slider("All label sizes",c.esp_text_scale,"esp_text_scale",75,150,1,"%");
        Slider("Background opacity",c.esp_text_bg,"esp_text_bg",0,100,1,"%");
        break;
    default:CargoOptions(c,option);break;
    }
}
void PlayerRow(const char* label,int& value,const char* key,PlayerOption option,BR_Config& c){
    const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;auto* draw=ImGui::GetWindowDrawList();
    ImGui::PushID(key);const auto id=ImGui::GetID("row");const auto iconMin=p+ImVec2{width-48,1};
    const ImRect iconBounds(iconMin-ImVec2{2,3},iconMin+ImVec2{20,21});
    const bool clicked=ImGui::InvisibleButton("row",{width,26},ImGuiButtonFlags_EnableNav|ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight);
    Remember(key);const bool hovered=ImGui::IsItemHovered(),gearHover=hovered&&iconBounds.Contains(ImGui::GetIO().MousePos);
    const auto popup=std::string("popup.")+key;
    if(ImGui::IsItemClicked(ImGuiMouseButton_Right)||(clicked&&gearHover))ImGui::OpenPopup(popup.c_str());
    else if(clicked)br_config_set(&c,key,!value);
#ifdef RR_MENU_TESTS
    testBounds[std::string("options.")+key]={iconBounds.Min,iconBounds.Max};
#endif
    auto& state=Animate(id,value!=0);Checkbox(draw,p+ImVec2{width-20,0},state);
    Text(draw,p+ImVec2{0,1},label,Mix(T::Muted,T::Text,std::max(state.value,state.hover)),18);
    auto& gearState=motion[ImGui::GetID("settings")];gearState.hover=Damp(gearState.hover,gearHover||ImGui::IsPopupOpen(popup.c_str())?1.f:0.f);
    Text(draw,iconMin,"\xEF\x80\x81",Tint(Mix(T::Muted,IM_COL32_WHITE,gearState.hover),.85f+.15f*gearState.hover),18,optionIcons);
    if(hovered)ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);Focus(p,p+ImVec2{width,26});
    const auto popupId=ImGui::GetID(popup.c_str());const bool open=ImGui::IsPopupOpen(popup.c_str());const float progress=open?PopupProgress(popupId):0;
    const float popupHeight=open?popupMotion[popupId].height:340;
    ImGui::SetNextWindowPos(ImVec2{std::floor(std::clamp(p.x+width-344,8.f,T::Width-352)+.5f),std::floor(std::clamp(p.y+28-(1-progress)*18,8.f,std::max(8.f,T::Height-popupHeight-8))+.5f)});
    ImGui::SetNextWindowSizeConstraints({344,0},{344,T::Height-48});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2{16,16});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,4);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*PopupFade(progress));
    if(ImGui::BeginPopup(popup.c_str(),ImGuiWindowFlags_NoSavedSettings)){
        const auto pos=ImGui::GetWindowPos();
        popupMotion[popupId].height=ImGui::GetWindowHeight();
        Text(ImGui::GetWindowDrawList(),pos+ImVec2{16,16},label,IM_COL32(220,225,228,255),18,medium);
        ImGui::GetWindowDrawList()->AddLine(pos+ImVec2{16,40},pos+ImVec2{328,40},Tint(T::Border));
        ImGui::SetCursorScreenPos(pos+ImVec2{16,50});PlayerOptions(c,option);ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);ImGui::PopID();
}
void PreviewLabel(ImDrawList* draw,ImVec2 p,const char* label,ImU32 color,float size,int background,bool centered=true){
    const auto measured=TextSize(label,size,labelFont);
    if(centered)p.x-=measured.x*.5f;
    const int alpha=(color>>24)&255;
    if(background>0)draw->AddRectFilled(p-ImVec2{3,1},p+ImVec2{measured.x+3,std::ceil(size*1.4f)+1},IM_COL32(0,0,0,alpha*background/100),std::min(4.f,size*.3f));
    for(const auto offset:{ImVec2{-.8f,0},ImVec2{.8f,0},ImVec2{0,-.8f},ImVec2{0,.8f}})
        Text(draw,p+offset,label,IM_COL32(0,0,0,alpha*180/255),size,labelFont);
    Text(draw,p,label,color,size,labelFont);
}
void PlayerPreview(BR_Config& c){
    namespace P=RobRunUI::PlayerPreview;
    BeginCard(1,"Preview",T::Height-T::Header-36);
    const auto canvas=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;const ImVec2 size{width,ImGui::GetContentRegionAvail().y};
    ImGui::InvisibleButton("##preview_model",size,ImGuiButtonFlags_MouseButtonRight);Remember("preview.model");
    const bool hovered=ImGui::IsItemHovered();
    if(ImGui::IsItemActive()&&ImGui::IsMouseDragging(1))preview.yaw=std::remainder(preview.yaw+ImGui::GetIO().MouseDelta.x*.012f,2*IM_PI);
    if(hovered&&ImGui::IsMouseDoubleClicked(1))preview.yaw=.35f;
    auto* draw=ImGui::GetWindowDrawList();draw->PushClipRect(canvas,canvas+size,true);
    const auto bounds=P::Draw(draw,canvas,size,c,preview);
    if(bounds.available){
        const auto& player=P::live;const float scale=c.esp_text_scale*.01f,center=(bounds.min.x+bounds.max.x)*.5f;
        if(c.enabled){
            if(c.show_name){
                const float nameY=bounds.min.y-P::LabelHeight(P::NameSize,scale)-5;
                PreviewLabel(draw,{center,nameY},player.name[0]?player.name:"YOU",P::Color(c,6),P::NameSize*scale,c.esp_text_bg);
            }
            float y=bounds.max.y+5;
            if(c.show_distance){PreviewLabel(draw,{center,y},"35 m",P::Color(c,8),P::LabelSize*scale,c.esp_text_bg);y+=P::LabelHeight(P::LabelSize,scale)+4;}
            if(c.show_weapon&&previewWeapons){
                const auto icon=P::WeaponLayout(c);
                if(icon.icon>=0){const auto& sprite=rr_weapon_icons[icon.icon];
                    draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(previewWeapons.Get())),{center-icon.width*.5f,y},{center+icon.width*.5f,y+icon.height},
                        {float(sprite.x)/RR_WEAPON_ATLAS_WIDTH,float(sprite.y)/RR_WEAPON_ATLAS_HEIGHT},
                        {float(sprite.x+sprite.w)/RR_WEAPON_ATLAS_WIDTH,float(sprite.y+sprite.h)/RR_WEAPON_ATLAS_HEIGHT},P::Color(c,7,int(icon.opacity*255)));
                    y+=icon.height+icon.gap;
                }
            }
            if(c.show_health&&c.esp_health_style!=1){char health[32];std::snprintf(health,sizeof(health),"HP: %d",player.health>=0?player.health:70);PreviewLabel(draw,{center,y},health,P::Color(c,BR_COLOR_HEALTH),P::LabelSize*scale,c.esp_text_bg);}
            if(c.show_armor&&player.armor>0)PreviewLabel(draw,{bounds.max.x+7,bounds.min.y+4},"ARMOR",P::Color(c,9),12*scale,c.esp_text_bg,false);
        }
    }else{
        const char* message=P::live.valid?"Character preview unavailable":"Join a game to preview your character";
        Text(draw,canvas+ImVec2{(width-TextSize(message,16).x)*.5f,190},message,T::Muted,16);
    }
    draw->PopClipRect();
    EndCard(1);
}
void PlayersPage(BR_Config& c){
    BeginCard(0,"Player visuals",T::Height-T::Header-36);
        PlayerRow("Enabled",c.enabled,"enabled",PlayerOption::Overlay,c);
        PlayerRow("Boxes",c.show_box,"show_box",PlayerOption::Box,c);
        PlayerRow("Health",c.show_health,"show_health",PlayerOption::Health,c);
        PlayerRow("Skeleton",c.show_skeleton,"show_skeleton",PlayerOption::Skeleton,c);
    PlayerRow("Chams",c.cham_on,"cham_on",PlayerOption::Chams,c);
    PlayerRow("Vehicle chams",c.vehicle_chams,"vehicle_chams",PlayerOption::VehicleChams,c);
    PlayerRow("Names",c.show_name,"show_name",PlayerOption::Name,c);
    PlayerRow("Weapon icon",c.show_weapon,"show_weapon",PlayerOption::Weapon,c);
    PlayerRow("Distance",c.show_distance,"show_distance",PlayerOption::Distance,c);
    PlayerRow("Armor",c.show_armor,"show_armor",PlayerOption::Armor,c);
    PlayerRow("Status flags",c.show_status,"show_status",PlayerOption::Status,c);
    EndCard(0);PlayerPreview(c);
}
struct ProfileUI {
    char search[128]{},name[33]{};
    bool loadAfterCreation=true;
    float modal=0;
    double refreshAt=0;
    std::string error;
    std::vector<RRProfiles::Info> cards;
} profiles;
bool AccentButton(const char* id,const char* label,ImVec2 pos,ImVec2 size,bool plus=false,float fontSize=18){
    ImGui::SetCursorScreenPos(pos);const bool pressed=ImGui::InvisibleButton(id,size,ImGuiButtonFlags_EnableNav);Remember(id);
    auto& state=Animate(ImGui::GetID(id));const float fade=1-state.hover*.22f-(ImGui::IsItemActive()?.12f:0);
    auto color=T::Accent;color.x*=fade;color.y*=fade;color.z*=fade;
    auto* draw=ImGui::GetWindowDrawList();draw->AddRectFilled(pos,pos+size,ImGui::GetColorU32(color),4);
    const auto textSize=TextSize(label,fontSize);const float extra=plus?22.f:0.f;
    const auto start=pos+ImVec2{(size.x-textSize.x-extra)*.5f,(size.y-textSize.y)*.5f};
    if(plus){const auto center=ImVec2{start.x+7,pos.y+size.y*.5f};draw->AddRectFilled(center-ImVec2{7,1.2f},center+ImVec2{7,1.2f},Tint(IM_COL32_BLACK),1);draw->AddRectFilled(center-ImVec2{1.2f,7},center+ImVec2{1.2f,7},Tint(IM_COL32_BLACK),1);}
    Text(draw,start+ImVec2{extra,0},label,IM_COL32_BLACK,fontSize);Focus(pos,pos+size);return pressed;
}
bool ProfileInput(const char* id,const char* hint,char* value,size_t count,ImVec2 position,float width,ImGuiInputTextFlags flags=0,ImU32 background=IM_COL32(32,38,44,255)){
    ImGui::SetCursorScreenPos(position);ImGui::SetNextItemWidth(width);ImGui::PushFont(medium,16);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{16,15});ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,4);
    ImGui::PushStyleColor(ImGuiCol_FrameBg,background);ImGui::PushStyleColor(ImGuiCol_TextDisabled,IM_COL32(113,123,133,255));
    const bool changed=ImGui::InputTextWithHint((std::string("##")+id).c_str(),hint,value,count,flags);Remember(id);
    ImGui::PopStyleColor(2);ImGui::PopStyleVar(2);ImGui::PopFont();return changed;
}
std::string ProfileDate(std::uint64_t stamp){
    if(!stamp)return "Never";const auto value=std::time_t(stamp),now=std::time(nullptr);std::tm date{},today{};
    if(localtime_s(&date,&value)||localtime_s(&today,&now))return "";
    if(date.tm_year==today.tm_year&&date.tm_yday==today.tm_yday)return "Today";
    char text[32]{};std::strftime(text,sizeof(text),"%d %b %Y",&date);return text;
}
void ProfileModal(){
    if(!ImGui::IsPopupOpen("##new_config_modal")){profiles.modal=0;return;}
    profiles.modal=Damp(profiles.modal,1,12);const float height=profiles.error.empty()?172.f:204.f;
    const ImVec2 size{479,height},pos=(ImVec2{T::Width,T::Height}-size)*.5f+ImVec2{0,(1-profiles.modal)*36};
    ImGui::SetNextWindowPos(pos);ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2{});ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*profiles.modal);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);ImGui::PushStyleColor(ImGuiCol_PopupBg,ImVec4{});
    if(ImGui::BeginPopup("##new_config_modal",ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollWithMouse)){
        auto* draw=ImGui::GetWindowDrawList();draw->PushClipRect({0,0},{T::Width,T::Height},false);
        draw->AddRectFilled({0,0},{T::Width,T::Height},Tint(IM_COL32(8,11,14,185)),10);
        for(int i=1;i<=7;++i){const float spread=i*3.5f;draw->AddRectFilled(pos-ImVec2{spread,spread-i*2.f},pos+size+ImVec2{spread,spread+i*2.f},Tint(IM_COL32(0,0,0,26/i)),5+spread*.4f);}
        draw->AddRectFilled(pos,pos+size,Tint(IM_COL32(28,32,37,255)),5);draw->PopClipRect();
        Text(draw,pos+ImVec2{15.5f,16},"Config name",T::Text,16);
        if(ImGui::IsWindowAppearing())ImGui::SetKeyboardFocusHere();
        const bool enter=ProfileInput("Config name","Name...",profiles.name,sizeof(profiles.name),pos+ImVec2{15.5f,44},448,ImGuiInputTextFlags_EnterReturnsTrue,IM_COL32(35,40,44,255));
        if(!profiles.error.empty())Text(draw,pos+ImVec2{15.5f,98},profiles.error.c_str(),IM_COL32(245,125,125,255),14);
        const float bottom=height-54;ImGui::SetCursorScreenPos(pos+ImVec2{15.5f,bottom});
        if(ImGui::InvisibleButton("Load after creation",{285,34},ImGuiButtonFlags_EnableNav))profiles.loadAfterCreation=!profiles.loadAfterCreation;
        Remember("Load after creation");auto& check=Animate(ImGui::GetID("Load after creation"),profiles.loadAfterCreation);
        Checkbox(draw,pos+ImVec2{15.5f,bottom+7},check);Text(draw,pos+ImVec2{45.5f,bottom+7},"Load after creation");
        const bool create=AccentButton("Create config","Create",pos+ImVec2{342.5f,bottom},{121,34},false,16);
        if(create||enter){
            if(!RRProfiles::Valid(profiles.name))profiles.error="Use 1-32 letters, numbers, spaces, - or _.";
            else if(RRProfiles::Exists(profiles.name))profiles.error="That config already exists.";
            else if(RRProfiles::Create(profiles.name,profiles.loadAfterCreation)){
                profiles.refreshAt=0;profiles.search[0]=0;profiles.error.clear();ImGui::CloseCurrentPopup();
            }else profiles.error="Could not create this config.";
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();ImGui::EndPopup();
    }
    ImGui::PopStyleColor();ImGui::PopStyleVar(3);
}
void ConfigsPage(){
    if(ImGui::GetTime()>=profiles.refreshAt){profiles.cards=RRProfiles::List();profiles.refreshAt=ImGui::GetTime()+2;}
    constexpr float cardWidth=262,cardHeight=155,gap=16;
    const float viewport=T::Width-T::Sidebar;const int columns=std::clamp(int((viewport-32+gap)/(cardWidth+gap)),1,3);
    const float gridWidth=columns*(cardWidth+gap)-gap,searchWidth=gridWidth-156;const auto header=contentOrigin+ImVec2{16,19};
    ImGui::SetNextItemAllowOverlap();const bool changed=ProfileInput("Search configs","Search...",profiles.search,sizeof(profiles.search),header,searchWidth);
    if(profiles.search[0]){
        ImGui::SetCursorScreenPos(header+ImVec2{searchWidth-32,14});
        if(ImGui::InvisibleButton("Clear config search",{18,18},ImGuiButtonFlags_EnableNav))profiles.search[0]=0;
        Remember("Clear config search");const auto center=header+ImVec2{searchWidth-23,23};auto* draw=ImGui::GetWindowDrawList();
        draw->AddLine(center-ImVec2{4,4},center+ImVec2{4,4},Tint(T::Muted),1.4f);draw->AddLine(center+ImVec2{-4,4},center+ImVec2{4,-4},Tint(T::Muted),1.4f);
    }
    if(AccentButton("New config","New config",header+ImVec2{gridWidth-140,0},{140,46},true,16)){
        profiles.name[0]=0;profiles.error.clear();profiles.loadAfterCreation=true;profiles.modal=0;ImGui::OpenPopup("##new_config_modal");
    }
    ImGui::SetCursorScreenPos(contentOrigin+ImVec2{16,80});ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2{});
    ImGui::BeginChild("##config_cards",{viewport-16,T::Height-T::Header-96},ImGuiChildFlags_None,ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();if(changed)ImGui::SetScrollY(0);
    const auto base=ImGui::GetWindowPos()-ImVec2{0,ImGui::GetScrollY()};auto* draw=ImGui::GetWindowDrawList();int visible=0;
    const auto filter=RRProfiles::Lower(profiles.search);
    for(const auto& card:profiles.cards){
        if(!card.builtin&&!filter.empty()&&RRProfiles::Lower(card.name).find(filter)==std::string::npos)continue;
        const auto at=base+ImVec2{float(visible%columns)*(cardWidth+gap),float(visible/columns)*(cardHeight+gap)};++visible;
        ImGui::PushID(card.name.c_str());draw->AddRectFilled(at,at+ImVec2{cardWidth,cardHeight},Tint(IM_COL32(32,38,44,255)),4);
        const bool loaded=RRProfiles::active==card.name;const char* status=loaded?"Loaded":"Unloaded";
        const float statusX=cardWidth-23.5f-TextSize(status,14).x;auto title=card.name;
        if(TextSize(title.c_str()).x>statusX-18){while(!title.empty()&&TextSize((title+"...").c_str()).x>statusX-18)title.pop_back();title+="...";}
        Text(draw,at+ImVec2{10,12},title.c_str());draw->AddCircleFilled(at+ImVec2{statusX+3.25f,21},3.25f,Tint(loaded?T::Lime:IM_COL32(113,123,133,255),loaded?.67f:.4f));
        Text(draw,at+ImVec2{statusX+11.5f,14},status,T::Muted,14);
        if(!card.builtin){
            const auto created="Created: "+ProfileDate(card.created);Text(draw,at+ImVec2{10,37},created.c_str(),IM_COL32(170,170,170,255),14);
            const auto last="Last Used: "+std::string(loaded?"Right now":card.lastUsed?ProfileDate(card.lastUsed):"Never");Text(draw,at+ImVec2{10,54},last.c_str(),IM_COL32(170,170,170,255),14);
        }
        const char* labels[]={"Load","Save","Delete"};const float positions[]={11,91,174},widths[]={70,70,77};
        for(int i=0;i<3;++i){
            ImGui::BeginDisabled(card.builtin&&i!=0);const auto id=std::string(labels[i])+"##"+card.name;
            if(AccentButton(id.c_str(),labels[i],at+ImVec2{positions[i],121},{widths[i],25})){
                const bool ok=i==0?RRProfiles::Load(card.name):i==1?RRProfiles::Save(card.name):RRProfiles::Remove(card.name);
                if(ok){profiles.refreshAt=0;profiles.error.clear();}else profiles.error="Could not "+RRProfiles::Lower(labels[i])+" this config.";
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }
    const int rows=(visible+columns-1)/columns;ImGui::SetCursorPos({0,std::max(1.f,rows*(cardHeight+gap)-gap)});ImGui::Dummy({gridWidth,1});ImGui::EndChild();
    if(!profiles.error.empty()&&!ImGui::IsPopupOpen("##new_config_modal"))Text(ImGui::GetWindowDrawList(),contentOrigin+ImVec2{16,T::Height-T::Header-24},profiles.error.c_str(),IM_COL32(245,125,125,255),13);
    ProfileModal();bottoms={0,0};
}
#include "ui/cargo_inventory.h"
#include "ui/skin_gallery.h"
void Pages(BR_Config& c){
    switch(current){
    case Players:
        PlayersPage(c);break;
    case Labels:
        PlayersPage(c);break;
    case Aim:AimControls(c,false);break;
    case AutoLoot:{
        BeginCard(0,"Auto Loot",272);TOGGLE("Enabled",auto_loot);TOGGLE("Epic",auto_loot_epic);
        TOGGLE("Legendary",auto_loot_legendary);TOGGLE("Cash",auto_loot_cash);EndCard(0);
        BeginCard(1,"Pickup",190);Slider("Pickup range",c.auto_loot_range,"auto_loot_range",50,250,100," m",2);
        const char* states[]={"Off","Ready","Paused","No inventory space","Waiting","Waiting for game","Picking up"};
        int state=c.telem_auto_loot_state;char status[80];std::snprintf(status,sizeof(status),"%s  /  %u collected",states[state>=0&&state<7?state:5],c.telem_auto_loot_collected);
        Text(ImGui::GetWindowDrawList(),ImGui::GetCursorScreenPos(),status,T::Muted,14);EndCard(1);
        BeginCard(0,"Auto Armor",142);TOGGLE("Replace broken armor",auto_armor);
        const char* armorStates[]={"Off","Ready","Paused","No usable spare","Waiting for equipment","Waiting for game"};
        int armorState=c.telem_auto_armor_state;
        char armorStatus[80];std::snprintf(armorStatus,sizeof(armorStatus),"%s / %u replaced",armorStates[armorState>=0&&armorState<6?armorState:5],c.telem_auto_armor_replaced);
        Text(ImGui::GetWindowDrawList(),ImGui::GetCursorScreenPos(),armorStatus,T::Muted,14);EndCard(0);break;
    }
    case Silent:AimControls(c,true);break;
    case CargoBags:
        CargoGallery(c);break;
    case Skins:
        SkinGallery(c);break;
    case CargoConfig:
        CargoConfiguration(c);break;
    case Cameras:
        BeginCard(0,"Camera ESP",190);TOGGLE("Show cameras",camera_esp);TOGGLE("Hide broken cameras",camera_skip_broken);TOGGLE("Detection zones",camera_zones);EndCard(0);
        BeginCard(0,"Alarm boxes",112);TOGGLE("Show alarm boxes",alarm_esp);EndCard(0);
        BeginCard(1,"Distance",244);Slider("Camera range",c.camera_distance,"camera_distance",25,1000,1," m");
        Slider("Zone range",c.camera_zone_distance,"camera_zone_distance",5,150,1," m");
        Slider("Alarm range",c.alarm_distance,"alarm_distance",25,1000,1," m");EndCard(1);break;
    case Radar:
        BeginCard(0,"Radar",142);TOGGLE("Show radar",radar_on);TOGGLE("Include world markers",radar_world);EndCard(0);
        BeginCard(1,"Filters & Display Settings",112);TOGGLE("Instant Loot",instant_loot);EndCard(1);break;
    case Colors:{
        BeginCard(0,"Palette",T::Height-T::Header-36,T::CardWidth*2+T::ColumnGap);
        const auto origin=ImGui::GetCursorScreenPos();const float inner=ImGui::GetContentRegionAvail().x;
        const float l0=origin.x,r0=origin.x+(inner-ColorColumnGap)*.5f,l1=r0+ColorColumnGap,r1=origin.x+inner;
        const float divider=(r0+l1)*.5f,bottom=ImGui::GetWindowPos().y+ImGui::GetWindowHeight()-T::CardBottomPadding-12;
        ImGui::GetWindowDrawList()->AddLine({divider,origin.y},{divider,bottom},Tint(T::CardSeparator));
        // Left: player colors with a visible and an occluded variant.
        ColorSection("Roles",l0,r0,true);
        ColorRow("Police",c,BR_COLOR_COP,true,l0,r0);ColorRow("Robbers",c,BR_COLOR_ROBBER,true,l0,r0);
        ColorRow("Citizens",c,BR_COLOR_CITIZEN,true,l0,r0);ColorRow("Civilians",c,BR_COLOR_CIVILIAN,true,l0,r0);
        ColorGap(l0,r0);ColorSection("Relationships",l0,r0,false);
        ColorRow("Clan members",c,BR_COLOR_CLAN,true,l0,r0);ColorRow("Police coworkers",c,BR_COLOR_COWORKER,true,l0,r0);
        ColorRow("Party members",c,BR_COLOR_PARTY,true,l0,r0);
        ColorGap(l0,r0);ColorSection("Markers",l0,r0,false);
        ColorRow("Default marker",c,0,true,l0,r0);ColorRow("Downed marker",c,5,true,l0,r0);
        // Right: single colors that stay the same through walls.
        ImGui::SetCursorScreenPos({l1,origin.y});
        ColorSection("Player labels",l1,r1,false);
        ColorRow("Name & status",c,6,false,l1,r1);ColorRow("Weapon",c,7,false,l1,r1);ColorRow("Distance",c,8,false,l1,r1);
        ColorRow("Armor",c,9,false,l1,r1);ColorRow("Health",c,BR_COLOR_HEALTH,false,l1,r1);
        ColorGap(l1,r1);ColorSection("Reticle",l1,r1,false);
        ColorRow("Aim circle",c,14,false,l1,r1);
        EndCard(0);break;}
    case Settings:{
        BeginCard(1,"System & Window",112);TOGGLE("Instant Loot",instant_loot);EndCard(1);
        BeginCard(1,"Weapon",112);TOGGLE("No recoil",no_recoil);EndCard(1);
        const bool captureError=c.streamproof&&(c.telem_overlay_capture_error||c.telem_menu_capture_error);
        BeginCard(0,"Interface",captureError?280.f:254.f);
        LocalToggle("Animated background",effects);LocalToggle("Reduced motion",reducedMotion);TOGGLE("Streamproof",streamproof);
        TOGGLE("Watermark",watermark);
        if(captureError){
            const auto p=ImGui::GetCursorScreenPos();
            char message[80];std::snprintf(message,sizeof(message),"Streamproof: Windows error %d",c.telem_overlay_capture_error?c.telem_overlay_capture_error:c.telem_menu_capture_error);
            Text(ImGui::GetWindowDrawList(),p,message,IM_COL32(245,125,125,255),14);
            ImGui::SetCursorScreenPos(p+ImVec2{0,26});ImGui::Dummy({0,0});
        }
        ImGui::SetCursorScreenPos(ImGui::GetCursorScreenPos()+ImVec2{0,10});
        if(Button("Unload",{0,34},"settings.unload",true))br_request_unload();
        EndCard(0);break;}
    case Camera:
        BeginCard(0,"Freecam",250);TOGGLE("Enabled",freecam);
        Slider("Flight speed",c.freecam_speed,"freecam_speed",100,5000,100," m/s",2);
        Slider("Mouse sensitivity",c.freecam_sensitivity,"freecam_sensitivity",20,300,100,"x",2);
        Text(ImGui::GetWindowDrawList(),ImGui::GetCursorScreenPos(),"F6 / WASD / Space + Ctrl / Shift",T::Muted,12);
        if(c.telem_freecam_state>1){
            const char* status=c.telem_freecam_state==3?"Camera in use":c.telem_freecam_state==4?"Camera restore failed":"Camera unavailable";
            Text(ImGui::GetWindowDrawList(),ImGui::GetCursorScreenPos()+ImVec2{0,22},status,T::Muted,14);
        }EndCard(0);break;
    case Configs:
        ConfigsPage();break;
    case Chams:
        PlayersPage(c);break; // Retired standalone tab; Chams and Vehicle chams now live as ESP rows.
    }
#undef TOGGLE
}
int Family(int page){return page==Players||page==Labels||page==Colors||page==Chams?0:page==Loot||page==Radar||page==Cameras||page==AutoLoot||page==Camera?1:page==CargoBags||page==CargoConfig?2:page==Skins?3:page==Silent?Aim+2:page+2;}
void Navigation(ImDrawList* draw,ImVec2 p,const char* label,int page,float y){
    ImGui::SetCursorScreenPos(p+ImVec2{29,y});const bool active=Family(target)==Family(page);
    if(ImGui::InvisibleButton(label,{172,35},ImGuiButtonFlags_EnableNav))Select(page);
    Remember(("nav."+std::string(label)).c_str());auto& state=Animate(ImGui::GetID(label),active);
    draw->AddRectFilled(p+ImVec2{29,y},p+ImVec2{201,y+35},Tint(IM_COL32(37,44,49,235),state.value+.32f*state.hover*(1-state.value)),5);
    if(state.value>.001f)draw->AddRectFilled(p+ImVec2{29,y+8},p+ImVec2{31,y+27},Tint(T::Lime,state.value),1);
    Text(draw,{p.x+58,SidebarTextY(label,p.y+y+17.5f)},label,Mix(T::Muted,T::Text,std::max(state.value,state.hover*.8f)),16);Focus(p+ImVec2{29,y},p+ImVec2{201,y+35});
}
void Sidebar(ImDrawList* draw,ImVec2 p){
    if(brand)draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(brand.Get())),p+ImVec2{18,34},p+ImVec2{126,70});

    float y=105;
    const char* groupNames[]={"Aimbot","Visuals","Miscellaneous"};
    const Icons::Glyph groupIcons[]={Icons::General,Icons::Visuals,Icons::Settings};
    for(int i=0;i<3;++i){
        ImGui::PushID(i);ImGui::SetCursorScreenPos(p+ImVec2{17,y});
        if(ImGui::InvisibleButton(groupNames[i],{184,35},ImGuiButtonFlags_EnableNav))expanded[i]=!expanded[i];
        Remember(groupNames[i]);auto& state=Animate(ImGui::GetID(groupNames[i]),(i==0&&(target==Aim||target==Silent))||(i==1&&(Family(target)==0||Family(target)==1||Family(target)==2))||(i==2&&(target==Settings||target==Skins||target==Configs)));
        draw->AddRectFilled(p+ImVec2{17,y},p+ImVec2{201,y+35},Tint(IM_COL32(32,38,43,230),state.value*.55f+state.hover*.3f),5);
        Icon(draw,groupIcons[i],p+ImVec2{40,y+17.5f},18,Tint(T::Lime,.75f+.25f*state.value));
        Text(draw,{p.x+56,SidebarTextY(groupNames[i],p.y+y+17.5f)},groupNames[i],T::CardHeading,16);
        const ImVec2 center=p+ImVec2{185,y+17.5f};const float sign=expanded[i]?-1.f:1.f;
        draw->AddLine(center+ImVec2{-3,-sign*1.5f},center+ImVec2{0,sign*1.5f},Tint(T::Dim),1.5f);
        draw->AddLine(center+ImVec2{0,sign*1.5f},center+ImVec2{3,-sign*1.5f},Tint(T::Dim),1.5f);
        Focus(p+ImVec2{17,y},p+ImVec2{201,y+35});y+=39;
        unfold[i]=Damp(unfold[i],expanded[i]?1.f:0.f,12);
        const int count=i==0?1:3;const float extent=43*count*unfold[i];
        draw->PushClipRect(p+ImVec2{0,y},p+ImVec2{T::Sidebar,y+extent},true);
        if(expanded[i]&&unfold[i]>.9f){
            if(i==0)Navigation(draw,p,"General",Aim,y+4);
            if(i==1){Navigation(draw,p,"Players",Players,y+4);Navigation(draw,p,"World",Radar,y+47);Navigation(draw,p,"Items",CargoBags,y+90);}
            if(i==2){Navigation(draw,p,"Settings",Settings,y+4);Navigation(draw,p,"Inventory",Skins,y+47);Navigation(draw,p,"Configs",Configs,y+90);}
        }
        draw->PopClipRect();y+=extent+18;ImGui::PopID();
    }

}
void Tabs(ImDrawList* draw,ImVec2 p){
    struct Tab {const char* label;int page;};
    const Tab players[]={{"ESP",Players},{"Colors",Colors}},world[]={{"Radar",Radar},{"Cameras",Cameras},{"Auto Loot",AutoLoot},{"Camera",Camera}},cargo[]={{"Items",CargoBags},{"Configuration",CargoConfig}},aim[]={{"Aimbot",Aim},{"Silent aim",Silent}},settings[]={{"Settings",Settings}},configs[]={{"Configs",Configs}};
    const int family=Family(current);const bool aiming=current==Aim||current==Silent;
    const Tab* tabs=family==0?players:family==1?world:family==2?cargo:aiming?aim:current==Settings?settings:configs;
    const int count=family==1?4:family==0||aiming||family==2?2:1;float x=T::Sidebar+T::ContentPadding,nextX=x,nextW=0;
    for(int i=0;i<count;++i){
        const float textWidth=TextSize(tabs[i].label,16).x,width=textWidth+40;
        const auto a=p+ImVec2{x,T::Header-66};ImGui::SetCursorScreenPos(a);ImGui::PushID(100+i);
        if(ImGui::InvisibleButton(tabs[i].label,{width,44},ImGuiButtonFlags_EnableNav)){if(tabs[i].page==CargoBags){cargoBrowse=false;cargoResetScroll=true;}Select(tabs[i].page);}
        Remember(("tab."+std::string(tabs[i].label)).c_str());auto& state=Animate(ImGui::GetID(tabs[i].label),tabs[i].page==target);
        draw->AddRectFilled(a,a+ImVec2{width,44},Tint(IM_COL32(33,39,43,110),state.hover),4);
        Text(draw,a+ImVec2{20,13},tabs[i].label,Mix(T::Dim,T::Text,std::max(state.value,state.hover*.75f)),16);Focus(a,a+ImVec2{width,44});
        if(tabs[i].page==target){nextX=x+18;nextW=textWidth+4;}
        ImGui::PopID();x+=width+16;
    }
    if(indicatorFamily!=family){indicatorX=nextX;indicatorW=nextW;indicatorFamily=family;}
    else {indicatorX=Damp(indicatorX,nextX,18);indicatorW=Damp(indicatorW,nextW,18);}
    draw->AddRectFilled(p+ImVec2{indicatorX,T::Header-24},p+ImVec2{indicatorX+indicatorW,T::Header-22},Tint(T::Lime),1);

}
ImFont* LoadFont(int resource,const char* name){
    HMODULE module=rr_own_module();auto found=FindResourceW(module,MAKEINTRESOURCEW(resource),MAKEINTRESOURCEW(10));if(!found)return nullptr;
    void* data=LockResource(LoadResource(module,found));const DWORD bytes=SizeofResource(module,found);if(!data||!bytes)return nullptr;
    ImFontConfig config;config.FontDataOwnedByAtlas=false;config.OversampleH=2;config.OversampleV=1;config.PixelSnapH=true;std::snprintf(config.Name,sizeof(config.Name),"%s",name);
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data,int(bytes),18,&config);
}
void Style(){
    auto& s=ImGui::GetStyle();s.WindowRounding=10;s.ChildRounding=5;s.FrameRounding=4;s.PopupRounding=6;s.ScrollbarRounding=3;s.GrabRounding=4;
    s.WindowBorderSize=s.ChildBorderSize=s.FrameBorderSize=0;s.PopupBorderSize=1;s.ScrollbarSize=6;s.ItemSpacing={8,6};s.FramePadding={8,5};s.WindowPadding={20,18};
    s.Colors[ImGuiCol_Text]=ImGui::ColorConvertU32ToFloat4(T::Text);s.Colors[ImGuiCol_TextDisabled]=ImGui::ColorConvertU32ToFloat4(T::Dim);
    s.Colors[ImGuiCol_WindowBg]=ImGui::ColorConvertU32ToFloat4(T::Background);s.Colors[ImGuiCol_ChildBg]=ImGui::ColorConvertU32ToFloat4(T::Card);
    s.Colors[ImGuiCol_PopupBg]=ImGui::ColorConvertU32ToFloat4(T::Chrome);s.Colors[ImGuiCol_Border]=ImGui::ColorConvertU32ToFloat4(T::Border);
    s.Colors[ImGuiCol_FrameBg]=s.Colors[ImGuiCol_Button]=ImGui::ColorConvertU32ToFloat4(T::Control);
    s.Colors[ImGuiCol_FrameBgHovered]=s.Colors[ImGuiCol_ButtonHovered]=ImGui::ColorConvertU32ToFloat4(T::Hover);
    s.Colors[ImGuiCol_FrameBgActive]=s.Colors[ImGuiCol_ButtonActive]={.21f,.26f,.28f,1};
    s.Colors[ImGuiCol_Header]={.17f,.21f,.23f,1};s.Colors[ImGuiCol_HeaderHovered]={.22f,.28f,.25f,1};s.Colors[ImGuiCol_HeaderActive]={.26f,.34f,.22f,1};
    s.Colors[ImGuiCol_CheckMark]=s.Colors[ImGuiCol_SliderGrab]=s.Colors[ImGuiCol_SliderGrabActive]=s.Colors[ImGuiCol_NavCursor]=T::Accent;
    s.Colors[ImGuiCol_Separator]={.17f,.2f,.23f,1};s.Colors[ImGuiCol_ScrollbarBg]={0,0,0,0};s.Colors[ImGuiCol_ScrollbarGrab]={.23f,.27f,.29f,1};
}
} // namespace

bool Initialize(ID3D11Device* device){
    if(!medium){
        body=LoadFont(201,"Montserrat Regular");medium=LoadFont(202,"Montserrat Medium");heading=LoadFont(203,"Montserrat SemiBold");optionIcons=LoadFont(205,"RobRun Icons");labelFont=LoadFont(206,"Noto Sans Medium ESP");
        skinBold=LoadFont(210,"Montserrat Bold");
        ImFontConfig config;config.FontDataOwnedByAtlas=false;config.OversampleH=3;config.OversampleV=2;config.PixelSnapH=false;std::snprintf(config.Name,sizeof(config.Name),"Phosphor Bold Navigation");
        icons=ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(RobRunUI::PhosphorFont::Data),RobRunUI::PhosphorFont::Size,20,&config);
        if(!body||!medium||!heading||!skinBold||!icons||!optionIcons||!labelFont)return false;ImGui::GetIO().FontDefault=body;
    }
    brand.Reset();const auto& pixels=RobRunUI::Brand::Pixels();
    if(pixels.empty())return false;
    constexpr unsigned w=RobRunUI::Brand::Width,h=RobRunUI::Brand::Height;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.Usage=D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA initial{pixels.data(),w*4,0};ComPtr<ID3D11Texture2D> texture;
    if(FAILED(device->CreateTexture2D(&desc,&initial,&texture))||FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&brand)))return false;
    RobRunUI::ModelPreview::UseDevice(device);
    previewWeapons.Reset();const auto& atlas=RobRunUI::Weapon::Pixels();if(atlas.empty())return false;
    desc.Width=RR_WEAPON_ATLAS_WIDTH;desc.Height=RR_WEAPON_ATLAS_HEIGHT;
    initial={atlas.data(),RR_WEAPON_ATLAS_WIDTH*4,0};texture.Reset();
    if(FAILED(device->CreateTexture2D(&desc,&initial,&texture))||FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&previewWeapons)))return false;
    cargoAtlas.Reset();const auto& cargo=RobRunUI::Cargo::Pixels();if(cargo.empty())return false;
    desc.Width=RR_CARGO_ATLAS_WIDTH;desc.Height=RR_CARGO_ATLAS_HEIGHT;initial={cargo.data(),RR_CARGO_ATLAS_WIDTH*4,0};texture.Reset();
    if(FAILED(device->CreateTexture2D(&desc,&initial,&texture))||FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&cargoAtlas)))return false;
    itemAtlas.Reset();const auto& items=RobRunUI::Items::Pixels();if(items.empty())return false;
    desc.Width=RR_ITEM_ATLAS_WIDTH;desc.Height=RR_ITEM_ATLAS_HEIGHT;initial={items.data(),RR_ITEM_ATLAS_WIDTH*4,0};texture.Reset();
    if(FAILED(device->CreateTexture2D(&desc,&initial,&texture))||FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&itemAtlas)))return false;
    skinAtlas.Reset();const auto& skins=RobRunUI::Skins::Pixels();if(skins.empty())return false;
    desc.Width=RR_SKIN_ATLAS_WIDTH;desc.Height=RR_SKIN_ATLAS_HEIGHT;initial={skins.data(),RR_SKIN_ATLAS_WIDTH*4,0};texture.Reset();
    return SUCCEEDED(device->CreateTexture2D(&desc,&initial,&texture))&&SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,&skinAtlas));
}
void Shutdown(){skinAtlas.Reset();itemAtlas.Reset();cargoAtlas.Reset();previewWeapons.Reset();brand.Reset();RobRunUI::ModelPreview::Reset();RobRunUI::PlayerPreview::cache.valid=false;body=medium=heading=skinBold=icons=optionIcons=labelFont=nullptr;motion.clear();popupMotion.clear();palettes.clear();binding=bindArmed=false;}
void CancelCapture(){binding=bindArmed=false;}
bool CapturingKey(){return binding;}
bool CaptureVirtualKey(int virtualKey){
    if(!binding||!bindArmed||virtualKey<1||virtualKey>254)return false;
    br_config_set(br_get(),bindSilent?"mb_key":"aa_key",virtualKey==VK_ESCAPE?0:virtualKey);
    CancelCapture();return true;
}
bool EffectsEnabled(){return effects;}
bool ReducedMotion(){return reducedMotion;}
bool BrowsingSkins(){return current==Skins&&skinCatalogOpen;}


void Render(BR_Config& c){
    Style();
    if(c.skin_select_15>=0)br_config_set(&c,"skin_select_15",-1);
    if(binding&&!bindArmed&&!ImGui::IsAnyMouseDown())bindArmed=true;
    if(current!=target){pageOpacity=Damp(pageOpacity,0,22);if(pageOpacity<.05f){current=target;pageOpacity=0;}}
    else pageOpacity=Damp(pageOpacity,1,18);
    if(reducedMotion){current=target;pageOpacity=1;}
    ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({T::Width,T::Height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2{});ImGui::PushFont(medium,18);
    constexpr auto flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoBackground;
    ImGui::Begin("RobRun##Menu",nullptr,flags);auto* draw=ImGui::GetWindowDrawList();const auto p=ImGui::GetWindowPos();
    const bool inventory = current == Skins;
    const float headerHeight = inventory ? SkinHeaderHeight : T::Header;
    draw->AddRectFilled(p+ImVec2{T::Sidebar,0},p+ImVec2{T::Width,T::Height},T::Background,10,ImDrawFlags_RoundCornersRight);
    draw->AddRectFilledMultiColor(p,p+ImVec2{T::Sidebar,T::Height},T::SidebarTop,T::SidebarTop,T::SidebarBottom,T::SidebarBottom);
    draw->AddRectFilled(p+ImVec2{T::Sidebar,0},p+ImVec2{T::Width,headerHeight},T::HeaderBackground,10,ImDrawFlags_RoundCornersTopRight);
    if(effects)MenuBackdrop::current.Draw(draw,p+ImVec2{T::Sidebar,0},p+ImVec2{T::Width,T::Height},reducedMotion?0:float(ImGui::GetTime()),T::Accent,ImGui::ColorConvertU32ToFloat4(T::Background),1,headerHeight,ImGui::ColorConvertU32ToFloat4(T::HeaderBackground));
    draw->AddLine(p+ImVec2{T::Sidebar,headerHeight-.5f},p+ImVec2{T::Width,headerHeight-.5f},IM_COL32(54,61,67,40));
    Sidebar(draw,p);
    if (inventory) SkinHeader(p); else Tabs(draw,p);
    ImGui::SetCursorScreenPos(p+ImVec2{T::Sidebar,headerHeight});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2{});
    const auto contentFlags=ImGuiWindowFlags_NoBackground|(inventory?(ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse):0);
    ImGui::BeginChild("##content",{T::Width-T::Sidebar,T::Height-headerHeight},ImGuiChildFlags_None,contentFlags);
    ImGui::PopStyleVar();contentOrigin=ImGui::GetWindowPos()-ImVec2{0,inventory?0.f:ImGui::GetScrollY()};bottoms={18,18};
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,pageOpacity);ImGui::BeginDisabled(current!=target);Pages(c);ImGui::EndDisabled();ImGui::PopStyleVar();
    if(!inventory){ImGui::SetCursorPos({0,std::max(bottoms[0],bottoms[1])});ImGui::Dummy({1,1});}
    ImGui::EndChild();
    if (inventory) SkinInspect(c,p);
    ImGui::End();ImGui::PopFont();ImGui::PopStyleVar();
}
}
