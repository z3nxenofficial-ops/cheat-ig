void InventoryColor(const char* label,int& value,const char* key,BR_Config& c){
    float rgb[]={float((value>>16)&255)/255,float((value>>8)&255)/255,float(value&255)/255};
    const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;Text(ImGui::GetWindowDrawList(),p+ImVec2{0,3},label,T::Muted);
    ImGui::PushID(key);ImGui::SetCursorScreenPos(p+ImVec2{width-110,0});ImGui::SetNextItemWidth(110);
    if(ImGui::ColorEdit3("##color",rgb,ImGuiColorEditFlags_NoInputs|ImGuiColorEditFlags_NoLabel|ImGuiColorEditFlags_NoAlpha|ImGuiColorEditFlags_NoTooltip))br_config_set(&c,key,(int(rgb[0]*255+.5f)<<16)|(int(rgb[1]*255+.5f)<<8)|int(rgb[2]*255+.5f));Remember(key);
    char hex[8];std::snprintf(hex,sizeof(hex),"%06X",value);Text(ImGui::GetWindowDrawList(),p+ImVec2{width-78,6},hex,T::Muted,14);ImGui::PopID();ImGui::SetCursorScreenPos(p+ImVec2{0,34});ImGui::Dummy({width,0});
}
ImU32 InventoryColorValue(int rgb){return IM_COL32((rgb>>16)&255,(rgb>>8)&255,rgb&255,255);}
#include "cargo_model_preview.h"
void CargoOptions(BR_Config& c,PlayerOption option){
    switch(option){
    case PlayerOption::CargoMain:Slider("Max distance",c.cargo_distance,"cargo_distance",25,1000,1," m");Toggle("Rarity colors",c.cargo_rarity_color,"cargo_rarity_color");break;
    case PlayerOption::CargoBox:Choice("Style",c.cargo_box_style,"cargo_box_style","Corners\0Full box\0");Slider("Fill opacity",c.cargo_box_fill,"cargo_box_fill",0,50,1,"%");Slider("Line width",c.cargo_line_width,"cargo_line_width",1,4,1," px");InventoryColor("Box color",c.cargo_color,"cargo_color",c);break;
    case PlayerOption::CargoName:InventoryColor("Name color",c.cargo_name_color,"cargo_name_color",c);Slider("Label size",c.cargo_text_scale,"cargo_text_scale",75,150,1,"%");Slider("Background opacity",c.cargo_text_bg,"cargo_text_bg",0,100,1,"%");break;
    case PlayerOption::CargoDistance:InventoryColor("Distance color",c.cargo_distance_color,"cargo_distance_color",c);break;
    case PlayerOption::CargoIcons:Slider("Icon size",c.cargo_icon_scale,"cargo_icon_scale",50,150,1,"%");break;
    case PlayerOption::CargoChams:InventoryColor("Chams color",c.cargo_cham_color,"cargo_cham_color",c);Slider("Opacity",c.cargo_cham_opacity,"cargo_cham_opacity",5,100,1,"%");break;
    default:break;
    }
}
void CargoConfiguration(BR_Config& c){
    BeginCard(0,"Item visuals",T::Height-T::Header-36);
    PlayerRow("Enabled",c.cargo_esp,"cargo_esp",PlayerOption::CargoMain,c);
    PlayerRow("Boxes",c.cargo_boxes,"cargo_boxes",PlayerOption::CargoBox,c);
    PlayerRow("Names",c.cargo_names,"cargo_names",PlayerOption::CargoName,c);
    PlayerRow("Distance",c.cargo_distances,"cargo_distances",PlayerOption::CargoDistance,c);
    PlayerRow("Icons",c.cargo_icons,"cargo_icons",PlayerOption::CargoIcons,c);
    PlayerRow("Chams",c.cargo_chams,"cargo_chams",PlayerOption::CargoChams,c);EndCard(0);
    BeginCard(1,"Preview",T::Height-T::Header-36);const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    std::vector<int> selected;std::vector<const char*> titles;for(int i=0;i<InventoryCount;++i)if(InventorySelected(c,i)){selected.push_back(i);titles.push_back(InventoryItem(i).title);}
    if(selected.empty()){Text(ImGui::GetWindowDrawList(),p+ImVec2{12,166},"Choose cargo or items in the Cargo tab.",T::Muted,16,medium);ImGui::Dummy({width,420});EndCard(1);return;}
    int focus=0;for(int i=0;i<int(selected.size());++i)if(selected[i]==cargoFocused)focus=i;InventoryCombo("cargo.preview",focus,titles,p,width);cargoFocused=selected[focus];const auto e=InventoryItem(cargoFocused);auto* draw=ImGui::GetWindowDrawList();
    auto a=p+ImVec2{42,111},b=p+ImVec2{width-42,311};const bool model=InventoryModelPreview(c,cargoFocused,a,b);
    if(!model)InventoryImage(draw,cargoFocused,a,b);
    if(c.cargo_esp){const auto color=c.cargo_rarity_color?cargoRarityColors[e.rarity]:InventoryColorValue(c.cargo_color);
        if(c.cargo_boxes){if(c.cargo_box_fill)draw->AddRectFilled(a,b,Tint(color,c.cargo_box_fill*.01f));if(c.cargo_box_style)draw->AddRect(a,b,Tint(color),0,0,float(c.cargo_line_width));else for(int corner=0;corner<4;++corner){const auto q=ImVec2{corner&1?b.x:a.x,corner&2?b.y:a.y};const ImVec2 dir{corner&1?-1.f:1.f,corner&2?-1.f:1.f};draw->AddLine(q,q+ImVec2{dir.x*28,0},Tint(color),float(c.cargo_line_width));draw->AddLine(q,q+ImVec2{0,dir.y*28},Tint(color),float(c.cargo_line_width));}}
        if(c.cargo_names){const auto name=CargoElide(e.title,width-12,13*c.cargo_text_scale*.01f);PreviewLabel(draw,{p.x+width*.5f,a.y-27},name.c_str(),InventoryColorValue(c.cargo_name_color),13*c.cargo_text_scale*.01f,c.cargo_text_bg);}
        if(c.cargo_distances)PreviewLabel(draw,{p.x+width*.5f,b.y+9},"35 m",InventoryColorValue(c.cargo_distance_color),11*c.cargo_text_scale*.01f,c.cargo_text_bg);
        if(c.cargo_icons){const float size=c.cargo_icon_scale*.6f;InventoryImage(draw,cargoFocused,{p.x+(width-size)*.5f,b.y+36},{p.x+(width+size)*.5f,b.y+36+size*.65f});}
    }Text(draw,p+ImVec2{(width-TextSize(model?"Right-drag to rotate":"Image preview",14).x)*.5f,392},model?"Right-drag to rotate":"Image preview",T::Muted,14);ImGui::SetCursorScreenPos(p+ImVec2{0,410});ImGui::Dummy({width,10});EndCard(1);
}
