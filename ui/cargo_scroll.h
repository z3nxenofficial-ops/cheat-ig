// Veil CS2 Inventory Changer scrollbar, in the menu's logical coordinates.
struct InventoryScrollState {
    float position=0,target=0,hover=0,grabFraction=.5f;
    bool dragging=false,visible=false;
    ImGuiID windowId=0;
    ImRect track,thumb,hitbox;
};
static InventoryScrollState cargoScroll[2]; // collection and catalogue stay independent
float InventoryScrollBlend(float dt){return 1.f-std::exp(-14.f*std::clamp(dt,0.f,.1f));}
void InventoryScroll(const char* id,InventoryScrollState& s,const ImRect& viewport,const ImRect& wheelBounds,
                     float contentHeight,bool reset,float wheelStep,float blend,float snapDistance=.1f){
    auto& io=ImGui::GetIO();const float maximum=std::max(0.f,contentHeight-viewport.GetHeight());
    if(reset){s.position=s.target=0;s.dragging=false;}
    else if(auto* previous=ImGui::FindWindowByID(s.windowId)){
        // Honor explicit navigation/test scroll requests; mouse scrolling is owned here.
        if(previous->ScrollTarget.y<FLT_MAX){s.target=previous->ScrollTarget.y-previous->ScrollTargetCenterRatio.y*viewport.GetHeight();s.position=s.target;}
    }
    const bool blocked=ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId);
    if(!blocked&&!io.KeyCtrl&&wheelBounds.Contains(io.MousePos)&&io.MouseWheel!=0&&!s.dragging)s.target-=io.MouseWheel*wheelStep;
    s.target=std::clamp(s.target,0.f,maximum);s.position=std::clamp(s.position,0.f,maximum);
    s.position=reducedMotion?s.target:ImLerp(s.position,s.target,blend);
    if(std::abs(s.target-s.position)<snapDistance)s.position=s.target;
    s.visible=maximum>0&&viewport.GetHeight()>8;
    const ImGuiID widget=ImGui::GetID(id);
    if(!s.visible){if(ImGui::GetActiveID()==widget)ImGui::ClearActiveID();s.dragging=false;s.hover=0;s.track=s.thumb=s.hitbox=ImRect();return;}
    s.track={{viewport.Max.x-16,viewport.Min.y},{viewport.Max.x-10,viewport.Max.y}};
    s.hitbox={{s.track.Min.x-6,viewport.Min.y},{viewport.Max.x-4,viewport.Max.y}};
    const float height=s.track.GetHeight(),thumbHeight=std::clamp(height*viewport.GetHeight()/contentHeight,std::min(36.f,height),height),travel=height-thumbHeight;
    float y=s.track.Min.y+travel*s.position/maximum;bool hovered=false;
    if(!blocked){
        ImGui::SetCursorScreenPos(s.hitbox.Min);ImGui::InvisibleButton(id,s.hitbox.GetSize());Remember(id);hovered=ImGui::IsItemHovered();
        if(ImGui::IsItemActivated())s.grabFraction=io.MousePos.y>=y&&io.MousePos.y<=y+thumbHeight?std::clamp((io.MousePos.y-y)/thumbHeight,0.f,1.f):.5f;
        s.dragging=ImGui::IsItemActive()&&ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if(s.dragging&&travel>0){s.target=std::clamp((io.MousePos.y-s.track.Min.y-thumbHeight*s.grabFraction)/travel,0.f,1.f)*maximum;s.position=s.target;y=s.track.Min.y+travel*s.position/maximum;}
        if(hovered||s.dragging)ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }else{if(ImGui::GetActiveID()==widget)ImGui::ClearActiveID();s.dragging=false;}
    s.hover=ImLerp(s.hover,float(hovered||s.dragging),blend);
    s.thumb={{s.track.Min.x+1,y},{s.track.Max.x-1,y+thumbHeight}};
    auto* draw=ImGui::GetWindowDrawList();draw->AddRectFilled(s.track.Min,s.track.Max,Tint(IM_COL32(32,38,44,230)),3);
    draw->AddRectFilled(s.thumb.Min,s.thumb.Max,Tint(T::Lime,.82f+.18f*s.hover),2);
}
