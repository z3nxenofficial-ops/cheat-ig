#pragma once
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include "../menu_bridge.h"
#include "../rr_weapon.h"
#include "local_model_renderer.h"
namespace RobRunUI::PlayerPreview {
struct State {float yaw=.35f,pitch=0,zoom=1;int role=0,visibility=0,distance=35;};
struct Bounds {ImVec2 min{},max{},head{};bool available=false;};
struct Cache {bool valid=false;};inline Cache cache;
inline RR_LOCAL_PREVIEW live{};
inline int ColorIndex(const State& s){const int slots[]={BR_COLOR_COP,BR_COLOR_ROBBER,BR_COLOR_CITIZEN,BR_COLOR_CLAN};return slots[std::clamp(s.role,0,3)];}
inline ImU32 Color(const BR_Config& c,int slot,int alpha=255){const auto* p=c.color[slot].rgb;return IM_COL32(p[0],p[1],p[2],alpha);}
inline ImU32 BodyColor(const BR_Config& c,const State& s){int slot=ColorIndex(s);if(c.visibility_colors&&s.visibility)slot=br_color_hidden_index(slot);return Color(c,slot);}
inline constexpr float NameSize=18,LabelSize=14;
inline float LabelHeight(float size,float scale){return std::ceil(size*scale*1.4f);}
inline RR_WEAPON_LAYOUT WeaponLayout(const BR_Config& c){
    auto icon=rr_weapon_scale_layout(rr_weapon_layout(live.weapon,35,1080),c.esp_weapon_scale);
    icon.width*=1.65f;icon.height*=1.65f;icon.gap*=1.65f;return icon;
}
inline Bounds Draw(ImDrawList* draw,ImVec2 origin,ImVec2 size,const BR_Config& c,State& s){
    RR_LOCAL_PREVIEW next{};game_local_preview(&next);
    const bool changed=next.valid!=live.valid||std::memcmp(next.part,live.part,sizeof(next.part))!=0;
    live=next;ModelPreview::appearance=next;if(changed)ModelPreview::renderer.hero=-1;
    s.role=!std::strcmp(live.role,"cop")?0:!std::strcmp(live.role,"robber")?1:2;
    cache.valid=false;Bounds bounds;std::array<ImVec2,16> joints{};unsigned valid=0;
    if(changed&&!live.valid){ModelPreview::renderer.mesh=ModelPreview::Mesh{};ModelPreview::renderer.loaded=false;}
    if(!live.valid)return bounds;
    const float textScale=c.esp_text_scale*.01f,top=c.show_name?LabelHeight(NameSize,textScale)+10:12;
    const auto weapon=WeaponLayout(c);
    const float bottom=10+(c.show_distance?LabelHeight(LabelSize,textScale)+4:0)
        +(c.show_weapon&&weapon.icon>=0?weapon.height+weapon.gap:0)
        +(c.show_health&&c.esp_health_style!=1?LabelHeight(LabelSize,textScale)+4:0);
    ModelAppearance material;if(c.cham_on){material.enabled=true;material.visible=0;const auto color=BodyColor(c,s);material.visibleColor=ImGui::ColorConvertU32ToFloat4(color);}
    draw->AddEllipseFilled(origin+ImVec2{size.x*.5f,size.y-bottom+6},{68,8},IM_COL32(8,12,16,125),0,40);
    bounds.available=ModelPreview::Draw(draw,1,s.yaw,origin+ImVec2{30,top},origin+ImVec2{size.x-30,size.y-bottom},bounds.min,bounds.max,joints,valid,{},0,material);
    cache.valid=bounds.available;if(!bounds.available)return bounds;
    bounds.head=joints[0];if(!c.enabled)return bounds;
    const auto color=BodyColor(c,s);const float line=float(c.line_w),skelLine=float(c.skel_line_w),height=bounds.max.y-bounds.min.y,width=bounds.max.x-bounds.min.x;
    if(c.show_box){
        if(c.esp_box_fill)draw->AddRectFilled(bounds.min,bounds.max,Color(c,ColorIndex(s),255*c.esp_box_fill/100));
        if(c.esp_box_style==1){draw->AddRect(bounds.min,bounds.max,IM_COL32(5,8,11,180),0,line+2);draw->AddRect(bounds.min,bounds.max,color,0,line);}
        else for(int x=0;x<2;++x)for(int y=0;y<2;++y){
            const ImVec2 p{x?bounds.max.x:bounds.min.x,y?bounds.max.y:bounds.min.y};
            const ImVec2 a=p+ImVec2{x?-width*.28f:width*.28f,0},b=p+ImVec2{0,y?-height*.28f:height*.28f};
            draw->AddLine(p,a,IM_COL32(5,8,11,180),line+2);draw->AddLine(p,b,IM_COL32(5,8,11,180),line+2);
            draw->AddLine(p,a,color,line);draw->AddLine(p,b,color,line);
        }
    }
    if(c.show_skeleton){
        const int edges[][2]={{0,1},{1,2},{2,3},{1,4},{4,5},{5,6},{1,7},{7,8},{8,9},{3,10},{10,11},{11,12},{3,13},{13,14},{14,15}};
        for(const auto& e:edges){draw->AddLine(joints[e[0]],joints[e[1]],IM_COL32(5,8,11,180),skelLine+2);draw->AddLine(joints[e[0]],joints[e[1]],color,skelLine);}
    }
    if(c.show_head){if(c.esp_head_style==1)draw->AddCircle(bounds.head,5,color,24,line);else draw->AddCircleFilled(bounds.head,4,color,24);}
    if(c.show_health&&c.esp_health_style!=0){
        draw->AddRectFilled(bounds.min+ImVec2{-8,-1},{bounds.min.x-3,bounds.max.y+1},IM_COL32(8,12,15,230));
        const float fraction=std::clamp((live.health>=0?live.health:70)/100.f,0.f,1.f);
        draw->AddRectFilled({bounds.min.x-7,bounds.min.y+height*(1-fraction)},{bounds.min.x-4,bounds.max.y},Color(c,BR_COLOR_HEALTH));
    }
    return bounds;
}
}
