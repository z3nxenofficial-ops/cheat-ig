/* Composition and dimensions follow CS2 Veil menu_new's Inventory Changer. */
static char cargoSearch[96]{};
static int cargoFocused=0,cargoCategory=0,cargoSubtype=0,cargoRarity=0;
static bool cargoBrowse=false,cargoResetScroll=false,cargoPopupLastFrame=false;
static constexpr float CargoTileWidth=195,CargoTileHeight=125,CargoRowHeight=139;
static constexpr int InventoryCount=RR_CARGO_COUNT+RR_ITEM_COUNT,InventoryGroupBase=InventoryCount;
#include "cargo_scroll.h"
static const char* cargoRarityNames[]={"No rarity","Common","Uncommon","Rare","Epic","Legendary","Exotic"};
static const char* cargoRarityKeys[]={"cargo_tier_none","cargo_tier_common","cargo_tier_uncommon","cargo_tier_rare","cargo_tier_epic","cargo_tier_legendary","cargo_tier_exotic"};
static const ImU32 cargoRarityColors[]={IM_COL32(181,188,192,255),IM_COL32(201,207,210,255),IM_COL32(111,207,137,255),IM_COL32(95,167,244,255),IM_COL32(188,130,242,255),IM_COL32(255,194,88,255),IM_COL32(245,119,117,255)};
static const char* inventoryCategories[]={"All","Cargo","Weapons","Ammo","Equipment","Medicine","Tools & keys","Valuables","Buildings","Upgrades","Other","Groups"};
// Exact InventoryItemType values, grouped without guessing from item names.
static constexpr int inventoryCategoryForType[]={3,4,4,2,4,4,2,6,6,6,6,5,7,2,2,7,2,10,10,8,8,8,8,9,9,9,9,9,9,10,9,9,6,7,4,9,9,9,7,6,10};
struct InventoryEntry {const char* id;const char* title;const char* setting;int rarity,type,key,x,y,w,h;bool cargo;};
InventoryEntry InventoryItem(int index){
    if(index<RR_CARGO_COUNT){const auto& v=rr_cargo_catalog[std::clamp(index,0,RR_CARGO_COUNT-1)];return {v.id,v.title,v.setting,v.rarity,-1,v.key,v.x,v.y,v.w,v.h,true};}
    const auto& v=rr_item_catalog[std::clamp(index-RR_CARGO_COUNT,0,RR_ITEM_COUNT-1)];return {v.id,v.title,v.setting,v.rarity,v.type,v.key,v.x,v.y,v.w,v.h,false};
}
int CargoRarityEnabled(const BR_Config& c,int rarity){const int v[]={c.cargo_tier_none,c.cargo_tier_common,c.cargo_tier_uncommon,c.cargo_tier_rare,c.cargo_tier_epic,c.cargo_tier_legendary,c.cargo_tier_exotic};return v[std::clamp(rarity,0,6)];}
const std::array<int,InventoryCount>& InventoryOrder(){
    static const auto order=[](){std::array<int,InventoryCount> values{};for(int i=0;i<InventoryCount;++i)values[i]=i;
        std::stable_sort(values.begin(),values.end(),[](int a,int b){return InventoryItem(a).rarity<InventoryItem(b).rarity;});return values;}();
    return order;
}
bool InventorySelected(const BR_Config& c,int index){
    if(index>=InventoryGroupBase)return CargoRarityEnabled(c,index-InventoryGroupBase)!=0;
    const auto e=InventoryItem(index);return c.cargo_mode?(e.cargo?rr_cargo_item_enabled(&c,index):rr_item_enabled(&c,index-RR_CARGO_COUNT))!=0:CargoRarityEnabled(c,e.rarity)!=0;
}
const char* InventoryKey(int index){return index>=InventoryGroupBase?cargoRarityKeys[index-InventoryGroupBase]:InventoryItem(index).setting;}
std::string CargoElide(const char* text,float width,float size=18){
    std::string v=text;while(!v.empty()&&TextSize((v==text?v:v+"...").c_str(),size,medium).x>width){auto at=v.size()-1;while(at&&(static_cast<unsigned char>(v[at])&0xc0)==0x80)--at;v.erase(at);}return v==text?v:v+"...";
}
void InventoryImage(ImDrawList* draw,int index,ImVec2 a,ImVec2 b,ImU32 tint=IM_COL32_WHITE){
    if(index<0||index>=InventoryCount)return;const auto e=InventoryItem(index);auto* texture=e.cargo?cargoAtlas.Get():itemAtlas.Get();if(!texture||e.w<=0||e.h<=0)return;
    const float scale=std::min((b.x-a.x)/e.w,(b.y-a.y)/e.h);const ImVec2 size{e.w*scale,e.h*scale},at=(a+b-size)*.5f;
    const float width=float(e.cargo?RR_CARGO_ATLAS_WIDTH:RR_ITEM_ATLAS_WIDTH),height=float(e.cargo?RR_CARGO_ATLAS_HEIGHT:RR_ITEM_ATLAS_HEIGHT);
    draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(texture)),at,at+size,{e.x/width,e.y/height},{(e.x+e.w)/width,(e.y+e.h)/height},Tint(tint));
}
bool InventoryCombo(const char* key,int& value,const std::vector<const char*>& options,ImVec2 at,float width){
    ImGui::PushID(key);ImGui::SetCursorScreenPos(at);bool changed=false;
    if(ImGui::InvisibleButton("field",{width,31},ImGuiButtonFlags_EnableNav))ImGui::OpenPopup("list");Remember(key);
    auto& state=Animate(ImGui::GetID("field"),ImGui::IsPopupOpen("list"));auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(at,at+ImVec2{width,31},Mix(IM_COL32(32,38,44,255),T::Hover,state.hover),4);
    const float labelY=(31-TextSize("Ag",18,medium).y)*.5f;
    Text(draw,at+ImVec2{12,labelY},CargoElide(options[std::clamp(value,0,int(options.size())-1)],width-43).c_str(),T::Text,18,medium);
    Text(draw,at+ImVec2{width-24,9},"\xEF\x80\x86",T::Muted,13,optionIcons);Focus(at,at+ImVec2{width,31});
    ImGui::SetNextWindowPos(at+ImVec2{0,35});ImGui::SetNextWindowSize({width,float(std::min(int(options.size()),8)*29+8)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{4,4});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,4);ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize,3);ImGui::PushStyleColor(ImGuiCol_PopupBg,IM_COL32(32,38,44,255));
    if(ImGui::BeginPopup("list",ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove)){
        for(int i=0;i<int(options.size());++i){const auto p=ImGui::GetCursorScreenPos();const float w=ImGui::GetContentRegionAvail().x;ImGui::PushID(i);
            if(ImGui::InvisibleButton("option",{w,29},ImGuiButtonFlags_EnableNav)){value=i;changed=true;ImGui::CloseCurrentPopup();}Remember((std::string(key)+"."+std::to_string(i)).c_str());
            auto* list=ImGui::GetWindowDrawList();if(i==value||ImGui::IsItemHovered())list->AddRectFilled(p,p+ImVec2{w,29},T::Control,3);
            if(i==value)list->AddCircleFilled(p+ImVec2{10,14.5f},2,T::Lime);Text(list,p+ImVec2{20,(29-TextSize("Ag",18,medium).y)*.5f},CargoElide(options[i],w-24).c_str(),i==value?T::Lime:T::Text,18,medium);ImGui::PopID();
        }ImGui::EndPopup();
    }ImGui::PopStyleColor();ImGui::PopStyleVar(5);ImGui::PopID();return changed;
}
void InventoryGlow(ImDrawList* draw,ImVec2 a,ImVec2 b,ImU32 color,float hover){
    const auto center=(a+b)*.5f;const ImVec2 radius{(b.x-a.x)*.44f,(b.y-a.y)*.40f},uv=ImGui::GetFontTexUvWhitePixel();const auto core=Tint(color,.23f+hover*.06f),edge=color&0x00ffffff;
    for(int i=0;i<24;++i){const float x=i*2*IM_PI/24,y=(i+1)*2*IM_PI/24;const auto index=draw->_VtxCurrentIdx;
        draw->PrimReserve(3,3);draw->PrimWriteIdx(ImDrawIdx(index));draw->PrimWriteIdx(ImDrawIdx(index+1));draw->PrimWriteIdx(ImDrawIdx(index+2));draw->PrimWriteVtx(center,uv,core);draw->PrimWriteVtx(center+ImVec2{std::cos(x)*radius.x,std::sin(x)*radius.y},uv,edge);draw->PrimWriteVtx(center+ImVec2{std::cos(y)*radius.x,std::sin(y)*radius.y},uv,edge);
    }
}
void InventoryTile(BR_Config& c,int index,ImVec2 a,bool collection){
    const bool group=index>=InventoryGroupBase;const auto e=InventoryItem(group?0:index);const int rarity=group?index-InventoryGroupBase:e.rarity;const auto b=a+ImVec2{CargoTileWidth,CargoTileHeight},remove=a+ImVec2{CargoTileWidth-27,7};const char* key=InventoryKey(index);const bool selected=group?CargoRarityEnabled(c,rarity)!=0:e.cargo?rr_cargo_item_enabled(&c,index)!=0:rr_item_enabled(&c,index-RR_CARGO_COUNT)!=0;
    ImGui::SetCursorScreenPos(a);ImGui::PushID(collection?"collection":"catalogue");
    if(ImGui::InvisibleButton(key,{CargoTileWidth,CargoTileHeight},ImGuiButtonFlags_EnableNav)){
        if(collection){if(ImRect(remove,remove+ImVec2{20,20}).Contains(ImGui::GetIO().MousePos))br_config_set(&c,key,0);else{cargoFocused=group?0:index;Select(CargoConfig);}}
        else{br_config_set(&c,"cargo_mode",group?0:1);br_config_set(&c,"cargo_type",0);br_config_set(&c,key,!selected);if(!group)cargoFocused=index;}
    }Remember(key);auto& state=Animate(ImGui::GetID(key),selected);auto* draw=ImGui::GetWindowDrawList();draw->AddRectFilled(a,b,Mix(IM_COL32(27,32,38,255),IM_COL32(32,38,45,255),state.hover),4);draw->PushClipRect(a,b,true);InventoryGlow(draw,a,b,cargoRarityColors[rarity],state.hover);
    if(group){int shown=0;for(int i=0;i<InventoryCount&&shown<3;++i)if(InventoryItem(i).rarity==rarity){InventoryImage(draw,i,a+ImVec2{10+shown*58.f,20},a+ImVec2{68+shown*58.f,90});++shown;}Text(draw,a+ImVec2{12,99},cargoRarityNames[rarity],T::Text,16,medium);}
    else InventoryImage(draw,index,a+ImVec2{20,5},a+ImVec2{175,121});
    draw->AddRectFilledMultiColor({a.x,b.y-21},{b.x,b.y-3},cargoRarityColors[rarity]&0x00ffffff,cargoRarityColors[rarity]&0x00ffffff,Tint(cargoRarityColors[rarity],.28f),Tint(cargoRarityColors[rarity],.28f));draw->AddRectFilled({a.x,b.y-3},b,Tint(cargoRarityColors[rarity]),4,ImDrawFlags_RoundCornersBottom);draw->PopClipRect();
    if(!collection&&selected){draw->AddRect(a,b,Tint(cargoRarityColors[rarity],.7f),4,0,1.5f);Checkbox(draw,remove,state);}
    if(collection){draw->AddRectFilled(remove,remove+ImVec2{20,20},Tint(IM_COL32(14,18,22,235)),3);draw->AddLine(remove+ImVec2{6,6},remove+ImVec2{14,14},Tint(T::Text),1.3f);draw->AddLine(remove+ImVec2{14,6},remove+ImVec2{6,14},Tint(T::Text),1.3f);}Focus(a,b);
    if(ImGui::IsItemHovered())ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);ImGui::PopID();
}
bool InventoryAction(const char* label,const char* key,bool danger,bool enabled){
    ImGui::BeginDisabled(!enabled);const auto p=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
    const bool clicked=ImGui::InvisibleButton(key,{width,36},ImGuiButtonFlags_EnableNav);Remember(key);auto& state=Animate(ImGui::GetID(key));auto* draw=ImGui::GetWindowDrawList();
    if(state.hover>.001f)draw->AddRectFilled(p,p+ImVec2{width,36},Tint(danger?IM_COL32(88,40,43,255):IM_COL32(40,48,55,255),state.hover),4);
    const ImU32 color=danger?IM_COL32(245,145,145,255):Mix(T::Text,T::Lime,state.hover);
    Text(draw,p+ImVec2{12,(36-TextSize(label,18,medium).y)*.5f},label,color,18,medium);Focus(p,p+ImVec2{width,36});ImGui::EndDisabled();return clicked;
}
void InventoryActions(BR_Config& c,const std::vector<int>& visible,bool groups,ImVec2 anchor){
    ImGui::SetNextWindowPos(anchor+ImVec2{0,36});ImGui::SetNextWindowSize({228,128});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{6,6});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,6);ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,1);
    ImGui::PushStyleColor(ImGuiCol_PopupBg,IM_COL32(27,32,38,255));ImGui::PushStyleColor(ImGuiCol_Border,IM_COL32(49,57,64,255));
    if(ImGui::BeginPopup("cargo.bulk",ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove)){
        if(InventoryAction("Select visible","cargo.select.all",false,!visible.empty())){br_config_set(&c,"cargo_mode",groups?0:1);br_config_set(&c,"cargo_type",0);for(int i:visible)br_config_set(&c,InventoryKey(i),1);ImGui::CloseCurrentPopup();}
        if(InventoryAction("Clear visible","cargo.select.none",false,!visible.empty())){for(int i:visible)br_config_set(&c,InventoryKey(i),0);ImGui::CloseCurrentPopup();}
        const auto p=ImGui::GetCursorScreenPos();auto* draw=ImGui::GetWindowDrawList();draw->AddLine(p+ImVec2{6,4},p+ImVec2{ImGui::GetContentRegionAvail().x-6,4},Tint(IM_COL32(49,57,64,255)));ImGui::Dummy({0,8});
        if(InventoryAction("Clear collection","cargo.clear.collection",true,true)){for(int i=0;i<InventoryCount;++i)br_config_set(&c,InventoryKey(i),0);for(auto key:cargoRarityKeys)br_config_set(&c,key,0);ImGui::CloseCurrentPopup();}
        ImGui::EndPopup();
    }ImGui::PopStyleColor(2);ImGui::PopStyleVar(4);
}
void CargoGallery(BR_Config& c){
    const ImVec2 p=contentOrigin;const float width=T::Width-T::Sidebar,height=T::Height-T::Header;std::vector<int> visible;
    if(cargoBrowse){
        if(ImGui::IsKeyPressed(ImGuiKey_Escape)&&!cargoPopupLastFrame&&!ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)){cargoBrowse=false;cargoResetScroll=true;}
        const ImVec2 bar=p+ImVec2{12,12};if(InventoryCombo("cargo.category",cargoCategory,{std::begin(inventoryCategories),std::end(inventoryCategories)},bar,150)){cargoSubtype=0;cargoResetScroll=true;br_config_set(&c,"cargo_mode",cargoCategory==11?0:1);br_config_set(&c,"cargo_type",0);}
        std::vector<const char*> subtypes{"All types"};std::vector<int> types{-2};if(cargoCategory!=1&&cargoCategory!=11)for(int i=0;i<41;++i)if(!cargoCategory||inventoryCategoryForType[i]==cargoCategory){subtypes.push_back(rr_item_types[i]);types.push_back(i);}if(cargoSubtype>=int(subtypes.size()))cargoSubtype=0;
        ImGui::BeginDisabled(subtypes.size()<2);if(InventoryCombo("cargo.subcategory",cargoSubtype,subtypes,bar+ImVec2{160,0},150))cargoResetScroll=true;ImGui::EndDisabled();
        std::vector<const char*> rarities{"All rarities"};rarities.insert(rarities.end(),std::begin(cargoRarityNames),std::end(cargoRarityNames));if(InventoryCombo("cargo.rarity",cargoRarity,rarities,bar+ImVec2{320,0},140))cargoResetScroll=true;
        const int toolbarColumns=std::max(1,int((width-48+20)/(CargoTileWidth+20)));const float searchX=bar.x+(toolbarColumns-1)*(CargoTileWidth+20);
        // Match Text()'s physical-pixel glyph density instead of downsampling a
        // full-size native ImGui font at fractional menu scales.
        const float previousDensity=GImGui->FontRasterizerDensity;
        ImGui::SetFontRasterizerDensity(ImGui::GetIO().DisplayFramebufferScale.x);
        ImGui::SetCursorScreenPos({searchX,bar.y});ImGui::SetNextItemWidth(CargoTileWidth);ImGui::PushFont(medium,18);ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{12,6.5f});ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,4);ImGui::PushStyleColor(ImGuiCol_TextDisabled,T::Muted);if(ImGui::InputTextWithHint("##cargo_search","Search items...",cargoSearch,sizeof(cargoSearch)))cargoResetScroll=true;Remember("cargo.search");ImGui::PopStyleColor();ImGui::PopStyleVar(2);ImGui::PopFont();
        ImGui::SetFontRasterizerDensity(previousDensity);
        ImGui::SetCursorScreenPos({searchX-130,bar.y});if(Button("Selection",{120,31},"cargo.selection",false,18))ImGui::OpenPopup("cargo.bulk");
        for(int position=0;position<(cargoCategory==11?7:InventoryCount);++position){const int i=cargoCategory==11?position:InventoryOrder()[position];const auto e=InventoryItem(i);const int rarity=cargoCategory==11?i:e.rarity;if(cargoRarity&&rarity!=cargoRarity-1)continue;
            if(cargoCategory!=11&&cargoCategory&&(e.cargo?cargoCategory!=1:inventoryCategoryForType[e.type]!=cargoCategory))continue;if(cargoCategory!=11&&types[cargoSubtype]!=-2&&(e.cargo||e.type!=types[cargoSubtype]))continue;
            if(cargoSearch[0]&&!ImStristr(cargoCategory==11?cargoRarityNames[rarity]:e.title,nullptr,cargoSearch,nullptr)&&!ImStristr(cargoCategory==11?"":e.id,nullptr,cargoSearch,nullptr))continue;visible.push_back(cargoCategory==11?InventoryGroupBase+i:i);
        }
        InventoryActions(c,visible,cargoCategory==11,{searchX-130,bar.y});
    }else if(c.cargo_mode){for(int i=0;i<InventoryCount;++i)if(InventorySelected(c,i))visible.push_back(i);}else for(int i=0;i<7;++i)if(CargoRarityEnabled(c,i))visible.push_back(InventoryGroupBase+i);
    const float top=cargoBrowse?57.f:12.f,gridHeight=height-top-12;
    const int columns=std::max(1,int((width-36+20)/(CargoTileWidth+20))),offset=cargoBrowse?0:1,total=int(visible.size())+offset,rows=(total+columns-1)/columns;
    const float contentHeight=rows?rows*CargoRowHeight-14.f:0.f;auto& scroll=cargoScroll[cargoBrowse?1:0];
    const ImRect viewport(p+ImVec2{0,top},p+ImVec2{width,height-12});
    InventoryScroll("cargo.scrollbar",scroll,viewport,viewport,contentHeight,cargoResetScroll,cargoBrowse?80.f:60.f,
                    InventoryScrollBlend(ImGui::GetIO().DeltaTime));cargoResetScroll=false;
    ImGui::SetNextWindowScroll({0,scroll.position});ImGui::SetNextWindowContentSize({0,contentHeight});
    ImGui::SetCursorScreenPos(p+ImVec2{12,top});ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::BeginChild("cargo.grid",{width-36,gridHeight},ImGuiChildFlags_None,ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);ImGui::PopStyleVar();scroll.windowId=ImGui::GetCurrentWindow()->ID;
    ImGuiListClipper clipper;clipper.Begin(rows,CargoRowHeight);
    while(clipper.Step())for(int row=clipper.DisplayStart;row<clipper.DisplayEnd;++row){for(int col=0;col<columns;++col){const int at=row*columns+col;if(at>=total)break;ImGui::SetCursorPos({col*(CargoTileWidth+20),row*CargoRowHeight});const auto a=ImGui::GetCursorScreenPos();
        if(!cargoBrowse&&at==0){if(ImGui::InvisibleButton("cargo.add",{CargoTileWidth,CargoTileHeight},ImGuiButtonFlags_EnableNav)){cargoBrowse=true;cargoResetScroll=true;}Remember("cargo.add");auto& s=Animate(ImGui::GetID("cargo.add"),false);auto* d=ImGui::GetWindowDrawList();d->AddRectFilled(a,a+ImVec2{CargoTileWidth,CargoTileHeight},Mix(IM_COL32(27,32,38,255),IM_COL32(33,39,47,255),s.hover),4);const auto center=a+ImVec2{CargoTileWidth*.5f,CargoTileHeight*.5f};const auto color=Tint(IM_COL32_WHITE,.65f+s.hover*.25f);d->AddRectFilled(center-ImVec2{28,2.5f},center+ImVec2{28,2.5f},color,2);d->AddRectFilled(center-ImVec2{2.5f,28},center+ImVec2{2.5f,28},color,2);Focus(a,a+ImVec2{CargoTileWidth,CargoTileHeight});}
        else InventoryTile(c,visible[at-offset],a,!cargoBrowse);
    }ImGui::SetCursorPos({0,(row+1)*CargoRowHeight});ImGui::Dummy({0,0});}
    if(cargoBrowse&&visible.empty()){ImGui::SetCursorPos({12,20});Text(ImGui::GetWindowDrawList(),ImGui::GetCursorScreenPos(),"No items match these filters.",T::Muted,16,medium);ImGui::Dummy({1,24});}ImGui::EndChild();Remember("cargo.grid.bounds");cargoPopupLastFrame=ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId);bottoms={height-18,height-18};
}
#include "cargo_configuration.h"
