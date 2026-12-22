// Veil palette: rounded saturation/value field, horizontal hue and editable HEX.
// BR_Config stores RGB only; opacity belongs to the relevant appearance slider.
struct PaletteState {
    float hue=0,saturation=0,value=0;
    bool initialized=false,editing=false,invalid=false;
    ImU32 last=0;
    char hex[7]{};
};
std::unordered_map<ImGuiID,PaletteState> palettes;
bool ParsePaletteHex(const char* text,ImU32& color){
    if(!text)return false;if(*text=='#')++text;
    if(std::strlen(text)!=6)return false;
    unsigned value=0;const auto parsed=std::from_chars(text,text+6,value,16);
    if(parsed.ec!=std::errc{}||parsed.ptr!=text+6)return false;
    color=IM_COL32((value>>16)&255,(value>>8)&255,value&255,255);return true;
}
template<class Sample>
void PaletteGradient(ImDrawList* draw,ImVec2 pos,ImVec2 size,float radius,int rows,int columns,Sample sample){
    const ImVec2 uv=ImGui::GetFontTexUvWhitePixel();rows+=16;
    const auto height=[&](int row){return row<8?radius*row/8:row<=rows-8?radius+(size.y-2*radius)*(row-8)/(rows-16):size.y-radius+radius*(row-(rows-8))/8;};
    const auto inset=[&](float y){const float d=y<radius?radius-y:y>size.y-radius?y-(size.y-radius):0;return d>0?radius-std::sqrt(std::max(0.f,radius*radius-d*d)):0;};
    for(int row=0;row<rows;++row){
        const float y0=height(row),y1=height(row+1),x0=inset(y0),x1=inset(y1);
        for(int col=0;col<columns;++col){
            const float a=float(col)/columns,b=float(col+1)/columns;
            const ImVec2 points[]={{x0+(size.x-2*x0)*a,y0},{x0+(size.x-2*x0)*b,y0},{x1+(size.x-2*x1)*b,y1},{x1+(size.x-2*x1)*a,y1}};
            draw->PrimReserve(6,4);const unsigned first=draw->_VtxCurrentIdx;
            for(unsigned offset:{0u,1u,2u,0u,2u,3u})draw->PrimWriteIdx(ImDrawIdx(first+offset));
            for(const auto& point:points)draw->PrimWriteVtx(pos+point,uv,sample(point.x/size.x,point.y/size.y));
        }
    }
}
void ColorSwatch(const char* label,BR_Config& config,int index,ImVec2 at,float size=16,float radius=3){
    const auto read=[&](){const auto& rgb=config.color[index].rgb;return IM_COL32(rgb[0],rgb[1],rgb[2],255);};
    const auto write=[&](ImU32 color){for(int c=0;c<3;++c)config.color[index].rgb[c]=(unsigned char)((color>>(8*c))&255);};
    const auto id=ImGui::GetID("##palette");auto& state=palettes[id];
    ImGui::SetCursorScreenPos(at-ImVec2{2,2});
    if(ImGui::InvisibleButton("##swatch",{size+4,size+4},ImGuiButtonFlags_EnableNav)){
        state.editing=state.invalid=false;ImGui::OpenPopup("##palette");
    }
    Remember(("color."+std::to_string(index)).c_str());auto& motionState=Animate(ImGui::GetID("##swatch"),ImGui::IsPopupOpen("##palette"));
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(at,at+ImVec2{size,size},Tint(read()),radius);
    draw->AddRect(at,at+ImVec2{size,size},Tint(Mix(IM_COL32(255,255,255,26),IM_COL32(255,255,255,110),motionState.hover)),radius,ImDrawFlags_None,1.f);
    Focus(at-ImVec2{2,2},at+ImVec2{size+2,size+2},radius);
    const auto* viewport=ImGui::GetMainViewport();const ImVec2 popupSize{288,306};
    const auto low=viewport->WorkPos+ImVec2{8,8},high=ImMax(low,viewport->WorkPos+viewport->WorkSize-popupSize-ImVec2{8,8});
    const float progress=ImGui::IsPopupOpen("##palette")?PopupProgress(id):0;
    ImGui::SetNextWindowPos({std::floor(std::clamp(at.x+size-popupSize.x,low.x,high.x)+.5f),std::floor(std::clamp(at.y+size+8-(1-progress)*18,low.y,high.y)+.5f)});
    ImGui::SetNextWindowSize(popupSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{16,16});ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,12);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*PopupFade(progress));
    if(ImGui::BeginPopup("##palette",ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoMove)){
        const auto pos=ImGui::GetWindowPos();draw=ImGui::GetWindowDrawList();
        if(!state.initialized||state.last!=read()){
            const auto rgb=ImGui::ColorConvertU32ToFloat4(read());float h,s,v;ImGui::ColorConvertRGBtoHSV(rgb.x,rgb.y,rgb.z,h,s,v);
            if(!state.initialized||s>.00001f)state.hue=h;state.saturation=s;state.value=v;state.initialized=true;
        }
        const ImVec2 field=pos+ImVec2{16,16},fieldSize{256,208},hue=pos+ImVec2{16,238};
        const auto drag=[&](const char* key,ImVec2 p,ImVec2 size){
            ImGui::SetCursorScreenPos(p);ImGui::InvisibleButton(key,size,ImGuiButtonFlags_EnableNav);
            Remember(("palette."+std::to_string(index)+"."+key).c_str());
            if(ImGui::IsItemHovered())ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            return ImGui::IsItemActive()&&ImGui::IsMouseDown(0);
        };
        bool changed=false;
        if(drag("sv",field,fieldSize)){
            state.saturation=ImSaturate((ImGui::GetIO().MousePos.x-field.x)/fieldSize.x);
            state.value=1-ImSaturate((ImGui::GetIO().MousePos.y-field.y)/fieldSize.y);changed=true;
        }
        if(ImGui::IsItemFocused()){
            if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow)){state.saturation=ImSaturate(state.saturation-.01f);changed=true;}
            if(ImGui::IsKeyPressed(ImGuiKey_RightArrow)){state.saturation=ImSaturate(state.saturation+.01f);changed=true;}
            if(ImGui::IsKeyPressed(ImGuiKey_UpArrow)){state.value=ImSaturate(state.value+.01f);changed=true;}
            if(ImGui::IsKeyPressed(ImGuiKey_DownArrow)){state.value=ImSaturate(state.value-.01f);changed=true;}
        }
        Focus(field,field+fieldSize,7);
        if(drag("hue",hue-ImVec2{0,3},{256,16})){state.hue=ImSaturate((ImGui::GetIO().MousePos.x-hue.x)/256);changed=true;}
        if(ImGui::IsItemFocused()){
            if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow)){state.hue=ImSaturate(state.hue-.005f);changed=true;}
            if(ImGui::IsKeyPressed(ImGuiKey_RightArrow)){state.hue=ImSaturate(state.hue+.005f);changed=true;}
        }
        Focus(hue-ImVec2{0,3},hue+ImVec2{256,13},4);
        if(changed){ImVec4 rgb{0,0,0,1};ImGui::ColorConvertHSVtoRGB(state.hue,state.saturation,state.value,rgb.x,rgb.y,rgb.z);write(ImGui::ColorConvertFloat4ToU32(rgb));state.invalid=false;}
        PaletteGradient(draw,field,fieldSize,7,24,24,[&](float s,float y){ImVec4 rgb{0,0,0,1};ImGui::ColorConvertHSVtoRGB(state.hue,s,1-y,rgb.x,rgb.y,rgb.z);return Tint(ImGui::ColorConvertFloat4ToU32(rgb));});
        PaletteGradient(draw,hue,{256,10},4,1,96,[&](float h,float){ImVec4 rgb{0,0,0,1};ImGui::ColorConvertHSVtoRGB(h,1,1,rgb.x,rgb.y,rgb.z);return Tint(ImGui::ColorConvertFloat4ToU32(rgb));});
        const ImVec2 selected=field+ImVec2{state.saturation*256,(1-state.value)*208};
        draw->AddCircleFilled(selected,6,Tint(T::Chrome),24);draw->AddCircleFilled(selected,4.5f,Tint(IM_COL32(232,226,216,255)),24);
        const float hueX=std::clamp(hue.x+state.hue*256,hue.x+3,hue.x+253);
        draw->AddRectFilled({hueX-3,hue.y-3},{hueX+3,hue.y+13},Tint(T::Chrome),3);
        draw->AddRectFilled({hueX-1.5f,hue.y-1},{hueX+1.5f,hue.y+11},Tint(T::Text),2);
        draw->AddLine(pos+ImVec2{16,258},pos+ImVec2{272,258},Tint(T::Border));
        state.last=read(); // HEX edits below refresh HSV on the next frame.
        if(!state.editing){const auto& rgb=config.color[index].rgb;std::snprintf(state.hex,sizeof(state.hex),"%02X%02X%02X",rgb[0],rgb[1],rgb[2]);}
        Text(draw,pos+ImVec2{16,271},"HEX",T::Muted,14);
        ImGui::SetCursorScreenPos(pos+ImVec2{56,264});ImGui::SetNextItemWidth(116);ImGui::PushFont(medium,16);
        const bool entered=ImGui::InputText("##hex",state.hex,sizeof(state.hex),ImGuiInputTextFlags_CharsHexadecimal|ImGuiInputTextFlags_AutoSelectAll|ImGuiInputTextFlags_EnterReturnsTrue);
        Remember(("palette."+std::to_string(index)+".hex").c_str());state.editing=ImGui::IsItemActive();
        if(entered||ImGui::IsItemDeactivatedAfterEdit()){ImU32 color=0;state.invalid=!ParsePaletteHex(state.hex,color);if(!state.invalid)write(color);}
        if(state.invalid)draw->AddRect(ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),Tint(IM_COL32(245,125,125,255)),4);
        ImGui::PopFont();
        draw->AddCircleFilled(pos+ImVec2{262,278},9,Tint(IM_COL32(76,84,91,255)),24);
        draw->AddCircleFilled(pos+ImVec2{262,278},7,Tint(read()),24);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
}
