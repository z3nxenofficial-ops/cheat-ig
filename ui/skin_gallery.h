/* Production Veil inventory layout: collection, catalog and centered item settings. */
bool skinCatalogOpen = false;
bool skinResetScroll = false;
int skinCategory = -1;
int skinPreview = -1;
int skinSaveError = -1;
bool skinInspectRequested = false;
char skinSearch[96]{};
std::string skinModelFilter;
InventoryScrollState skinCollectionScroll, skinCatalogScroll;
constexpr int SkinSexCategory = 15;

int SkinSelected(const BR_Config& c, int category) {
    switch (category) {
#define SKIN_GET(index, field) case index: return c.field;
        RR_SKIN_FIELDS(SKIN_GET)
#undef SKIN_GET
        default: return -1;
    }
}

std::string SkinModelKey(const RR_SKIN_ITEM& item) {
    if (rr_skin_categories[item.category].group == 3) return {};
    if (item.category == RRProfiles::WeaponCategory) return RRProfiles::WeaponModelKey(item);
    std::string model = item.id;
    const auto suffix = model.find_last_of('_');
    if (suffix != std::string::npos) model.resize(suffix);
    return model;
}

int SkinWeaponIndex(const std::string& id) {
    for (int index = 0; index < RR_SKIN_COUNT; ++index) {
        const auto& item = rr_skin_catalog[index];
        if (item.category == RRProfiles::WeaponCategory && id == item.id) return index;
    }
    return -1;
}

RRProfiles::WeaponSkins SkinSavedWeapons(const BR_Config& c) {
    RRProfiles::Initialize();
    return RRProfiles::CurrentWeaponSkins(c);
}

bool SkinIsSaved(const BR_Config& c, int index) {
    const auto& item = rr_skin_catalog[index];
    if (item.category != RRProfiles::WeaponCategory) return SkinSelected(c, item.category) == index;
    const auto selections = SkinSavedWeapons(c);
    const auto saved = selections.find(SkinModelKey(item));
    return saved != selections.end() && saved->second == item.id;
}

std::string SkinModelLabel(const RR_SKIN_ITEM& item) {
    std::string label = SkinModelKey(item);
    const bool weapon = rr_skin_categories[item.category].group == 0;
    bool first = true;
    for (auto& ch : label) {
        if (ch == '_') {
            ch = ' ';
            first = true;
            continue;
        }
        if ((first || weapon) && ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        first = false;
    }
    return label;
}

std::string SkinCardSubtitle(const RR_SKIN_ITEM& item) {
    auto label = SkinModelLabel(item);
    if (label.empty()) return rr_skin_categories[item.category].title;
    const int group = rr_skin_categories[item.category].group;
    if (group == 1 || group == 2) {
        if (const char* suffix = std::strrchr(item.id, '_')) label += " / " + std::string(suffix + 1);
    }
    return label;
}

std::string SkinSearchKey(const char* begin, const char* end) {
    std::string key;
    for (; begin != end; ++begin) {
        const auto ch = static_cast<unsigned char>(*begin);
        if (ch >= 'A' && ch <= 'Z') key += char(ch + 'a' - 'A');
        else if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch >= 128) key += *begin;
    }
    return key;
}

bool SkinMatches(int index, const std::vector<std::string>& words) {
    if (words.empty()) return true;
    static const auto keys = [] {
        std::array<std::string, RR_SKIN_COUNT> values;
        for (int i = 0; i < RR_SKIN_COUNT; ++i) {
            const auto& item = rr_skin_catalog[i];
            const auto model = SkinCardSubtitle(item);
            const char* fields[] = {item.title, item.id, model.c_str(), rr_skin_categories[item.category].title,
                                    cargoRarityNames[std::clamp(item.rarity, 0, 6)]};
            for (const char* field : fields) {
                values[i] += SkinSearchKey(field, field + std::strlen(field));
                values[i] += ' ';
            }
        }
        return values;
    }();
    return std::all_of(words.begin(), words.end(), [&](const auto& word) {
        return keys[index].find(word) != std::string::npos;
    });
}

void SkinOpenBrowser(bool catalog) {
    if (skinCatalogOpen == catalog) return;
    skinCatalogOpen = catalog;
    skinPreview = -1;
}

void SkinImage(ImDrawList* draw, const RR_SKIN_ITEM& item, ImVec2 at, ImVec2 area) {
    if (!skinAtlas || item.w <= 0 || item.h <= 0) {
        const char* label = "Preview unavailable";
        Text(draw, at + (area - TextSize(label, 12)) * .5f, label, T::Muted, 12);
        return;
    }
    const float scale = std::min(area.x / item.w, area.y / item.h);
    const ImVec2 size{item.w * scale, item.h * scale};
    at += (area - size) * .5f;
    draw->AddImage(
        ImTextureRef(reinterpret_cast<ImTextureID>(skinAtlas.Get())), at, at + size,
        {float(item.x) / RR_SKIN_ATLAS_WIDTH, float(item.y) / RR_SKIN_ATLAS_HEIGHT},
        {float(item.x + item.w) / RR_SKIN_ATLAS_WIDTH, float(item.y + item.h) / RR_SKIN_ATLAS_HEIGHT},
        Tint(IM_COL32_WHITE));
}

constexpr float SkinHeaderHeight = 111;
constexpr ImU32 SkinCardColor = IM_COL32(27, 32, 38, 255);
constexpr ImU32 SkinPanelColor = IM_COL32(25, 30, 34, 255);

bool SkinSave(BR_Config& c, int itemIndex, bool remove, bool enable) {
    const auto& item = rr_skin_catalog[itemIndex];
    const int category = item.category;
    if (category == RRProfiles::WeaponCategory) {
        auto weapons = SkinSavedWeapons(c);
        const auto model = SkinModelKey(item);
        if (remove) weapons.erase(model);
        else weapons[model] = item.id;
        if (!RRProfiles::StoreWeaponSkins(std::move(weapons))) return false;
        if(enable){br_config_set(&c,"skin_enabled",1);if(!br_config_save())return false;}
        skinSaveError = -1;
        return true;
    }
    char key[32];
    std::snprintf(key, sizeof(key), "skin_select_%d", category);
    const int original = SkinSelected(c, category);
    const int enabled = c.skin_enabled;
    br_config_set(&c, key, remove ? -1 : itemIndex);
    if (enable) br_config_set(&c, "skin_enabled", 1);
    if (br_config_save()) {
        skinSaveError = -1;
        return true;
    }
    br_config_set(&c, key, original);
    if (enable) br_config_set(&c, "skin_enabled", enabled);
    return false;
}

void SkinHeader(ImVec2 window) {
    const char* title = "Inventory Changer";
    const auto at = window + ImVec2{T::Sidebar + 24, SkinHeaderHeight - 58};
    const auto size = ImVec2{TextSize(title, 18, medium).x + 40, 40};
    ImGui::SetCursorScreenPos(at);
    if (ImGui::InvisibleButton("skins.loadout", size, ImGuiButtonFlags_EnableNav)) SkinOpenBrowser(false);
    Remember("skins.loadout");
    const auto& motion = Animate(ImGui::GetID("skins.loadout"));
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, at + size, Mix(T::Control, T::Hover, motion.hover), 5);
    Text(draw, at + (size - TextSize(title, 18, medium)) * .5f, title, IM_COL32_WHITE, 18, medium);
    Focus(at, at + size);

}

void SkinCross(ImDrawList* draw, ImVec2 center, ImU32 color) {
    draw->AddLine(center - ImVec2{4, 4}, center + ImVec2{4, 4}, color, 1.2f);
    draw->AddLine(center - ImVec2{4, -4}, center + ImVec2{4, -4}, color, 1.2f);
}

void SkinFilters(ImVec2 at, float searchX) {
    std::vector<const char*> categories{"All"};
    std::vector<int> categoryIds{-1};
    int categoryChoice = 0;
    for (int category = 0; category < RR_SKIN_CATEGORY_COUNT; ++category) {
        if (category == SkinSexCategory) continue;
        if (category == skinCategory) categoryChoice = int(categories.size());
        categories.push_back(rr_skin_categories[category].title);
        categoryIds.push_back(category);
    }
    if (InventoryCombo("skins.category", categoryChoice, categories, at, 150)) {
        skinCategory = categoryIds[categoryChoice];
        skinModelFilter.clear();
        skinResetScroll = true;
    }

    if (skinCategory >= 0 && rr_skin_categories[skinCategory].group != 3) {
        std::vector<std::string> keys{""};
        std::vector<std::string> labels{"All models"};
        for (const auto& item : rr_skin_catalog) {
            if (item.category != skinCategory) continue;
            auto key = SkinModelKey(item);
            if (std::find(keys.begin(), keys.end(), key) != keys.end()) continue;
            keys.push_back(std::move(key));
            labels.push_back(SkinModelLabel(item));
        }
        std::vector<const char*> options;
        for (const auto& label : labels) options.push_back(label.c_str());
        auto it = std::find(keys.begin(), keys.end(), skinModelFilter);
        int choice = it == keys.end() ? 0 : int(std::distance(keys.begin(), it));
        if (InventoryCombo("skins.model", choice, options, at + ImVec2{160, 0}, 150)) {
            skinModelFilter = keys[choice];
            skinResetScroll = true;
        }
    }

    const ImVec2 search{searchX, at.y};
    auto* draw = ImGui::GetWindowDrawList();
    const auto searchEnd = search + ImVec2{195, 31};
    const bool searchHovered = ImGui::IsMouseHoveringRect(search, searchEnd) &&
                               !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    draw->AddRectFilled(search, searchEnd, Tint(searchHovered ? IM_COL32(37,44,51,255) : IM_COL32(32,38,44,255)), 4);
    ImGui::SetCursorScreenPos(search);
    ImGui::SetNextItemWidth(skinSearch[0] ? 162.f : 195.f);
    const float previousDensity = GImGui->FontRasterizerDensity;
    ImGui::SetFontRasterizerDensity(ImGui::GetIO().DisplayFramebufferScale.x);
    ImGui::PushFont(medium, 16);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{12, 7.5f});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{});
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, T::Muted);
    if (ImGui::InputTextWithHint("##skins.search", "Search...", skinSearch, sizeof(skinSearch),
                                 ImGuiInputTextFlags_EscapeClearsAll)) skinResetScroll = true;
    Remember("skins.search");
    if (ImGui::IsItemActive()) draw->AddRect(search, searchEnd, Tint(T::Border), 4);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::SetFontRasterizerDensity(previousDensity);
    if (skinSearch[0]) {
        const auto clear = search + ImVec2{162, 0};
        const ImVec2 clearSize{30, 31};
        ImGui::SetCursorScreenPos(clear);
        if (ImGui::InvisibleButton("skins.search.clear", clearSize, ImGuiButtonFlags_EnableNav)) {
            skinSearch[0] = 0;
            skinResetScroll = true;
        }
        Remember("skins.search.clear");
        auto& hover = Animate(ImGui::GetID("skins.search.clear"));
        SkinCross(draw, clear + clearSize * .5f, Mix(T::Muted, T::Text, hover.hover));
        Focus(clear, clear + clearSize);
    }
}

void SkinCard(BR_Config& c, int index, ImVec2 at, ImVec2 size) {
    ImGui::SetCursorScreenPos(at);
    auto* draw = ImGui::GetWindowDrawList();
    const auto end = at + size;
    if (index < 0) {
        if (ImGui::InvisibleButton("skins.add", size, ImGuiButtonFlags_EnableNav)) SkinOpenBrowser(true);
        Remember("skins.add");
        const auto& state = Animate(ImGui::GetID("skins.add"));
        draw->AddRectFilled(at, end, Mix(SkinCardColor, IM_COL32(33,39,47,255), state.hover), 4);
        const auto center = (at + end) * .5f;
        const auto color = Tint(IM_COL32_WHITE, .65f + .25f * state.hover);
        draw->AddRectFilled(center - ImVec2{28, 2.5f}, center + ImVec2{28, 2.5f}, color, 2);
        draw->AddRectFilled(center - ImVec2{2.5f, 28}, center + ImVec2{2.5f, 28}, color, 2);
        Focus(at, end);
        return;
    }

    const auto& item = rr_skin_catalog[index];
    const bool saved = !skinCatalogOpen;
    const ImVec2 remove = end - ImVec2{24, size.y - 6};
    ImGui::PushID(index);
    ImGui::SetNextItemAllowOverlap();
    const bool pressed = ImGui::InvisibleButton("skin", size, ImGuiButtonFlags_EnableNav);
    const std::string key = "skin." + std::string(item.id);
    Remember(key.c_str());
    const bool overRemove = saved && ImRect(remove, remove + ImVec2{18, 18}).Contains(ImGui::GetIO().MousePos);
    if ((pressed && !overRemove) || (saved && ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        skinPreview = index;
        skinInspectRequested = true;
        skinSaveError = -1;
    }
    const auto& state = Animate(ImGui::GetID("skin"), skinPreview == index);
    draw->AddRectFilled(at, end, Mix(SkinCardColor, IM_COL32(32,38,45,255), state.hover), 4);
    const ImU32 rarity = cargoRarityColors[std::clamp(item.rarity, 0, 6)];
    InventoryGlow(draw, at, end, rarity, state.hover);
    SkinImage(draw, item, at + ImVec2{20, 4}, {155, 115});
    const ImU32 clear = rarity & ~IM_COL32_A_MASK;
    const ImU32 glow = Tint(rarity, .31f);
    draw->AddRectFilledMultiColor({at.x, end.y - 21}, {end.x, end.y - 3}, clear, clear, glow, glow);
    draw->PushClipRect({at.x, end.y - 3}, end, true);
    draw->AddRectFilled(at, end, Tint(rarity), 4, ImDrawFlags_RoundCornersBottom);
    draw->PopClipRect();
    if (skinPreview == index) draw->AddRect(at, end, Tint(rarity, .72f), 4, 0, 1.5f);
    Focus(at, end);
    if (saved) {
        ImGui::SetCursorScreenPos(remove);
        if (ImGui::InvisibleButton("remove", {18, 18}, ImGuiButtonFlags_EnableNav)) {
            skinSaveError = SkinSave(c, index, true, false) ? -1 : index;
        }
        Remember((key + ".remove").c_str());
        const auto& hover = Animate(ImGui::GetID("remove"));
        const auto center = remove + ImVec2{9, 9};
        draw->AddCircleFilled(center, 9, Tint(IM_COL32_BLACK, .39f + .32f * hover.hover));
        SkinCross(draw, center, Mix(T::Muted, T::Text, hover.hover));
        Focus(remove, remove + ImVec2{18, 18});
    }
    ImGui::PopID();
}

bool SkinModalButton(const char* key, const char* label, ImVec2 p, ImVec2 size, bool primary = false) {
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(key, size, ImGuiButtonFlags_EnableNav);
    Remember(key);
    const auto& motion = Animate(ImGui::GetID(key));
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(p, p + size,
        primary ? Mix(T::Lime, IM_COL32(152,211,45,255), .75f * motion.hover) :
                  Mix(T::Control, T::Hover, motion.hover), 4);
    Text(draw, p + (size - TextSize(label, 16, medium))*.5f, label,
         primary ? T::Background : IM_COL32(220,225,228,255), 16, medium);
    Focus(p, p + size);
    return clicked;
}

void SkinInspect(BR_Config& c, ImVec2 window) {
    if (skinInspectRequested) {
        ImGui::OpenPopup("##SkinEdit");
        skinInspectRequested = false;
    }
    if (skinPreview < 0) return;

    constexpr ImVec2 size{760, 440};
    const auto center = window + ImVec2{T::Width / 2, T::Height / 2};
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::ColorConvertU32ToFloat4(SkinPanelColor));
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4{0, 0, 0, 120.f / 255});
    const bool open = ImGui::BeginPopupModal("##SkinEdit", nullptr, ImGuiWindowFlags_NoTitleBar |
                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    if (!open) {
        skinPreview = -1;
        return;
    }

    const int index = skinPreview;
    const auto& item = rr_skin_catalog[index];
    const auto& category = rr_skin_categories[item.category];
    const bool weapon = item.category == RRProfiles::WeaponCategory;
    const bool saved = SkinIsSaved(c, index);
    const bool appliedSelection = c.skin_enabled && (weapon?saved:SkinSelected(c, item.category) == index);
    const int rarity = std::clamp(item.rarity, 0, 6);
    const auto p = ImGui::GetWindowPos();
    auto* draw = ImGui::GetWindowDrawList();
    const auto preview = p + ImVec2{24, 24};
    const auto previewEnd = preview + ImVec2{248, 392};
    const ImU32 rarityColor = cargoRarityColors[rarity];
    draw->AddRectFilled(preview, previewEnd, Tint(IM_COL32(18,23,27,255)), 4);
    InventoryGlow(draw, preview + ImVec2{0, -20}, preview + ImVec2{248, 348}, rarityColor, 0);
    SkinImage(draw, item, preview + ImVec2{12, 72}, {224, 178});
    const auto model = SkinModelLabel(item);
    const auto caption = model.empty() ? std::string(item.title) : model + " | " + item.title;
    constexpr float captionWidth = 248 - 28;
    const auto captionSize = TextSize(caption.c_str(), 16, medium, captionWidth);
    const float captionY = previewEnd.y - 20 - captionSize.y;
    draw->AddRectFilled({preview.x + 14, captionY - 14}, {previewEnd.x - 14, captionY - 11}, Tint(rarityColor), 2);
    Text(draw, {preview.x + (248 - captionSize.x)*.5f, captionY},
         caption.c_str(), IM_COL32(220,225,228,255), 16, medium, captionWidth);

    const auto right = p + ImVec2{296, 24};
    constexpr float rightWidth = 440;
    Text(draw, right, "Item settings", T::CardHeading, 18, body);
    draw->AddLine(right + ImVec2{0, 28}, right + ImVec2{rightWidth, 28}, Tint(T::Border));
    const auto field = [&](const char* label, const char* value, float y, ImU32 color = T::Text) {
        Text(draw, right + ImVec2{0, y}, label, T::Muted, 18, medium);
        draw->AddRectFilled(right + ImVec2{0, y + 24}, right + ImVec2{rightWidth, y + 55}, Tint(T::Control), 4);
        Text(draw, right + ImVec2{10, y + 29}, CargoElide(value, rightWidth - 20, 16).c_str(), color, 16, medium);
    };
    const char* states[] = {
        "Saved for this category", "Waiting for game assets", "Applied locally",
        "Preparing vehicle view", "Equip the matching weapon", "Could not apply this skin",
        "Select a skin for this vehicle model", "Refreshing vehicle appearance", "Exit the vehicle to apply"
    };
    const char* status = !saved ? "Preview" : !appliedSelection ? "Saved. Click Change to apply." :
                         states[std::clamp(c.telem_skin[item.category], 0, 8)];
    field("Category", category.title, 44);
    field(model.empty() ? "Skin" : "Model / variant", model.empty() ? item.title : SkinCardSubtitle(item).c_str(), 111);
    field("Rarity", cargoRarityNames[rarity], 178, rarityColor);
    Text(draw, right + ImVec2{0, 257}, status, T::Muted, 16, medium);
    if (skinSaveError == index) Text(draw, right + ImVec2{0, 316}, "Could not save. Try again.", IM_COL32(238,153,140,255), 16, medium);

    bool done = false;
    if (saved && SkinModalButton("skins.reset", "Reset skin", right + ImVec2{318, 246}, {122, 34})) {
        done = SkinSave(c, index, true, false);
        if (!done) skinSaveError = index;
    }
    draw->AddLine(right + ImVec2{0, 342}, right + ImVec2{rightWidth, 342}, Tint(T::Border));
    const auto footer = right + ImVec2{0, 356};
    const auto saveAt = footer;
    const ImVec2 saveSize{126.f, 36};
    if (SkinModalButton("skins.save", "Save selection", saveAt, saveSize, false)) {
        done = SkinSave(c, index, false, false);
        if (!done) skinSaveError = index;
    }
    const bool close = SkinModalButton("skins.close", "Cancel", footer + ImVec2{148, 0}, {96, 36});
    if (SkinModalButton("skins.apply", saved ? "Change" : "Add to inventory", footer + ImVec2{256, 0}, {184, 36}, true)) {
        done = SkinSave(c, index, false, true);
        if (!done) skinSaveError = index;
    }
    if (done || close || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
        skinPreview = -1;
        if (done) SkinOpenBrowser(false);
    }
    ImGui::EndPopup();
}

void SkinGallery(BR_Config& c) {
    constexpr ImVec2 card{195, 125};
    constexpr float gapX = 20, gapY = 14;
    constexpr float paneWidth = T::Width - T::Sidebar, paneHeight = T::Height - SkinHeaderHeight;
    constexpr int columns = std::max(1, int((paneWidth - 48 + gapX) / (card.x + gapX)));
    const auto at = contentOrigin + ImVec2{12, 12};
    if (skinCatalogOpen) {
        if (skinPreview < 0 && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) SkinOpenBrowser(false);
        if (skinCatalogOpen) SkinFilters(at, at.x + (columns - 1)*(card.x + gapX));
    }

    std::vector<int> visible;
    if (skinCatalogOpen) {
        std::vector<std::string> words;
        const char* word = skinSearch;
        while (*word) {
            word += std::strspn(word, " \t\r\n");
            const char* end = word + std::strcspn(word, " \t\r\n");
            auto key = SkinSearchKey(word, end);
            if (!key.empty()) words.push_back(std::move(key));
            word = end;
        }
        for (int i = 0; i < RR_SKIN_COUNT; ++i) {
            const auto& item = rr_skin_catalog[i];
            if (item.category == SkinSexCategory) continue;
            if (skinCategory >= 0 && item.category != skinCategory) continue;
            if (!skinModelFilter.empty() && SkinModelKey(item) != skinModelFilter) continue;
            if (SkinMatches(i, words)) visible.push_back(i);
        }
    } else {
        visible.push_back(-1);
        for (const auto& [model, id] : SkinSavedWeapons(c)) {
            const int saved = SkinWeaponIndex(id);
            if (saved >= 0 && SkinModelKey(rr_skin_catalog[saved]) == model) visible.push_back(saved);
        }
        for (int category = 0; category < RR_SKIN_CATEGORY_COUNT; ++category) {
            if (category == RRProfiles::WeaponCategory || category == SkinSexCategory) continue;
            const int saved = SkinSelected(c, category);
            if (saved >= 0 && saved < RR_SKIN_COUNT && rr_skin_catalog[saved].category == category)
                visible.push_back(saved);
        }
    }
    // Keep the add tile first, and show cards with previews first within each rarity.
    std::stable_sort(visible.begin() + (skinCatalogOpen ? 0 : 1), visible.end(), [](int a, int b) {
        const auto& left = rr_skin_catalog[a];
        const auto& right = rr_skin_catalog[b];
        if (left.rarity != right.rarity) return left.rarity > right.rarity;
        return (left.w > 0) > (right.w > 0);
    });

    const bool browsing = skinCatalogOpen;
    const float gridTop = browsing ? 57.f : 0.f;
    const float topPadding = browsing ? 0.f : 12.f;
    const float bottomPadding = browsing ? 14.f : 12.f;
    const int rows = (int(visible.size()) + columns - 1) / columns;
    constexpr float rowHeight = card.y + gapY;
    const float contentHeight = rows ? rows * rowHeight - gapY : 0.f;
    const auto paneEnd = contentOrigin + ImVec2{paneWidth, paneHeight};
    const ImRect trackBounds(contentOrigin + ImVec2{0, gridTop + topPadding}, paneEnd - ImVec2{0, bottomPadding});
    const ImRect wheelBounds(contentOrigin + ImVec2{0, gridTop}, paneEnd);
    auto& scroll = browsing ? skinCatalogScroll : skinCollectionScroll;
    const float scrollBlend = ImSaturate(ImGui::GetIO().DeltaTime * 14.f);
    InventoryScroll("skins.scrollbar", scroll, trackBounds, wheelBounds, contentHeight, browsing && skinResetScroll,
                    browsing ? 80.f : 60.f, scrollBlend, browsing ? .2f : .1f);
    if (browsing) skinResetScroll = false;

    ImGui::SetCursorScreenPos(contentOrigin + ImVec2{12, gridTop});
    ImGui::SetNextWindowScroll({0, scroll.position});
    ImGui::SetNextWindowContentSize({0, contentHeight + topPadding + bottomPadding});
    constexpr auto gridFlags = ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::BeginChild(browsing ? "skins.catalog.grid" : "skins.collection.grid", {paneWidth - 42, paneHeight - gridTop},
                      ImGuiChildFlags_None, gridFlags);
    scroll.windowId = ImGui::GetCurrentWindow()->ID;
    ImGui::SetCursorPosY(topPadding);
    if (visible.empty()) {
        const auto emptyAt = ImGui::GetCursorScreenPos() + ImVec2{0, 6};
        Text(ImGui::GetWindowDrawList(), emptyAt, "No items found", T::Muted, 18, medium);
        ImGui::Dummy({1, 30});
        if (Button("Clear filters", {146, 34}, "skins.clear-filters")) {
            skinSearch[0] = 0;
            skinCategory = -1;
            skinModelFilter.clear();
            skinResetScroll = true;
        }
    } else {
        ImGuiListClipper clipper;
        clipper.Begin(rows, rowHeight);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                ImGui::SetCursorPosY(topPadding + row * rowHeight);
                const auto origin = ImGui::GetCursorScreenPos();
                for (int column = 0; column < columns; ++column) {
                    const int offset = row * columns + column;
                    if (offset >= int(visible.size())) break;
                    SkinCard(c, visible[offset], origin + ImVec2{column * (card.x + gapX), 0}, card);
                }
                ImGui::SetCursorScreenPos(origin + ImVec2{0, rowHeight - ImGui::GetStyle().ItemSpacing.y});
                ImGui::Dummy({1, 0});
            }
        }
    }
    ImGui::EndChild();
    if (skinSaveError >= 0 && skinPreview < 0) {
        Text(ImGui::GetWindowDrawList(), contentOrigin + ImVec2{12, T::Height - SkinHeaderHeight - 24},
             "Could not save. Try again.", IM_COL32(238,153,140,255), 16, medium);
    }
}
