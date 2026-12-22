/* menu_bridge.h - Shared integer settings, limits, colors and menu telemetry.
 * BR_SETTINGS is the schema used for declarations, defaults and validation.
 */
#ifndef MENU_BRIDGE_H
#define MENU_BRIDGE_H
#include <wchar.h>
#include "rr_cargo_catalog.h"
#include "rr_item_catalog.h"
#include "rr_skin_catalog.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BR_MAGIC 0x57444D31u
#define BR_VERSION 52u
#define BR_AIM_KEY_MIN 0
#define BR_FREECAM_SETTINGS(X) \
    X(freecam, 0, 0, 1) \
    X(freecam_speed, 600, 100, 5000) \
    X(freecam_sensitivity, 100, 20, 300)
#define BR_AIM_AUTO_BONE 10
#define BR_COLOR_BASE_COUNT 21
/* Append pairs so color0..color41 in existing profiles keep their meaning. */
#define BR_COLOR_PARTY (BR_COLOR_BASE_COUNT * 2)
#define BR_COLOR_PARTY_HIDDEN (BR_COLOR_PARTY + 1)
#define BR_COLOR_HEALTH (BR_COLOR_PARTY_HIDDEN + 1)
#define BR_COLOR_COUNT (BR_COLOR_HEALTH + 1)
enum { BR_COLOR_COP=15, BR_COLOR_ROBBER, BR_COLOR_CITIZEN,
       BR_COLOR_CIVILIAN, BR_COLOR_CLAN, BR_COLOR_COWORKER };
static inline int br_color_hidden_index(int visible){
    return visible==BR_COLOR_PARTY?BR_COLOR_PARTY_HIDDEN:
           (visible>=0&&visible<BR_COLOR_BASE_COUNT?visible+BR_COLOR_BASE_COUNT:-1);
}

/* Shared schema for the native menu, defaults and on-disk settings.
 * Each entry is a field, default, minimum and maximum. */
#define BR_SETTINGS(X) \
    X(skin_enabled,0,0,1) \
    RR_SKIN_SETTINGS(X) \
    BR_FREECAM_SETTINGS(X) \
    X(auto_loot, 0, 0, 1) \
    X(instant_loot, 0, 0, 1) \
    X(auto_armor, 0, 0, 1) \
    X(auto_loot_epic, 1, 0, 1) \
    X(auto_loot_legendary, 1, 0, 1) \
    X(auto_loot_cash, 1, 0, 1) \
    X(auto_loot_range, 180, 50, 250) \
    X(enabled, 1, 0, 1) \
    X(show_box, 1, 0, 1) \
    X(show_skeleton, 1, 0, 1) \
    X(show_name, 1, 0, 1) \
    X(show_armor, 1, 0, 1) \
    X(show_distance, 1, 0, 1) \
    X(show_weapon, 1, 0, 1) \
    X(show_head, 1, 0, 1) \
    X(show_self, 0, 0, 1) \
    X(show_clan, 1, 0, 1) \
    X(show_police, 1, 0, 1) \
    X(esp_ignore_downed, 0, 0, 1) \
    X(esp_ignore_civilians, 0, 0, 1) \
    X(esp_ignore_police, 0, 0, 1) \
    X(esp_ignore_team, 0, 0, 1) \
    X(esp_ignore_party, 0, 0, 1) \
    X(cham_on, 0, 0, 1) \
    X(cham_native, 1, 0, 1) \
    X(cham_glow, 400, 100, 1500) \
    X(cham_rim, 300, 50, 800) \
    X(cham_through_walls, 1, 0, 1) \
    X(cham_players, 1, 0, 1) \
    X(max_distance, 30000, 0, 40000) \
    X(box_distance, 30000, 0, 200000) \
    X(skel_distance, 15000, 0, 200000) \
    X(line_w, 1, 1, 4) \
    X(skel_line_w, 1, 1, 4) \
    X(radar_on, 1, 0, 1) \
    X(radar_range, 150, 25, 500) \
    X(aa_on, 0, 0, 1) \
    X(aa_show_fov, 1, 0, 1) \
    X(aa_fov_px, 150, 30, 600) \
    X(aa_key, 0x12, BR_AIM_KEY_MIN, 254) \
    X(aa_smooth, 0, 0, 100) \
    X(aa_aim_cal, 100, 100, 100) \
    X(aa_dist, 0, 0, 1000) \
    X(aa_target_clan, 0, 0, 1) \
    X(aa_target_police, 0, 0, 1) \
    X(aa_bone, 0, 0, BR_AIM_AUTO_BONE) \
    X(aa_los_on, 0, 0, 1) \
    X(aa_closest_first, 0, 0, 1) \
    X(show_loot, 0, 0, 1) \
    X(show_loot_nodes, 0, 0, 1) \
    X(loot_tier_none, 1, 0, 1) \
    X(loot_tier_common, 1, 0, 1) \
    X(loot_tier_uncommon, 1, 0, 1) \
    X(loot_tier_rare, 1, 0, 1) \
    X(loot_tier_epic, 1, 0, 1) \
    X(loot_tier_legendary, 1, 0, 1) \
    X(loot_tier_exotic, 1, 0, 1) \
    X(vehicle_chams, 0, 0, 1) \
    X(show_containers, 0, 0, 1) \
    X(show_doors, 0, 0, 1) \
    X(show_dropped_loot, 0, 0, 1) \
    X(show_vehicle_loot, 0, 0, 1) \
    X(radar_world, 0, 0, 1) \
    X(show_crouch, 0, 0, 1) \
    X(show_health, 0, 0, 1) \
    X(show_vehicle_markers, 0, 0, 1) \
    X(show_vehicle_occupants, 0, 0, 1) \
    X(streamproof, 0, 0, 1) \
    X(visibility_colors, 1, 0, 1) \
    X(mb_on, 0, 0, 1) \
    X(mb_fov_px, 150, 30, 600) \
    X(mb_bone, 0, 0, BR_AIM_AUTO_BONE) \
    X(mb_los_on, 1, 0, 1) \
    X(aa_ignore_downed, 1, 0, 1) \
    X(aa_ignore_civilians, 1, 0, 1) \
    X(aa_ignore_police, 1, 0, 1) \
    X(mb_show_fov, 1, 0, 1) \
    X(mb_dist, 0, 0, 1000) \
    X(mb_target_clan, 0, 0, 1) \
    X(mb_target_police, 0, 0, 1) \
    X(mb_closest_first, 0, 0, 1) \
    X(mb_ignore_downed, 1, 0, 1) \
    X(mb_ignore_civilians, 1, 0, 1) \
    X(mb_ignore_police, 1, 0, 1) \
    X(camera_esp, 1, 0, 1) \
    X(camera_skip_broken, 1, 0, 1) \
    X(camera_zones, 0, 0, 1) \
    X(camera_distance, 300, 25, 1000) \
    X(camera_zone_distance, 50, 5, 150) \
    X(alarm_esp, 1, 0, 1) \
    X(alarm_distance, 300, 25, 1000) \
    X(aa_ignore_team, 1, 0, 1) \
    X(aa_ignore_party, 1, 0, 1) \
    X(mb_ignore_team, 1, 0, 1) \
    X(mb_ignore_party, 1, 0, 1) \
    X(aa_target_line, 1, 0, 1) \
    X(mb_target_line, 1, 0, 1) \
    X(esp_box_style, 0, 0, 1) \
    X(esp_box_fill, 0, 0, 50) \
    X(esp_health_style, 0, 0, 2) \
    X(esp_head_style, 0, 0, 1) \
    X(esp_text_scale, 100, 75, 150) \
    X(esp_text_bg, 32, 0, 100) \
    X(esp_weapon_scale, 100, 50, 150) \
    X(show_status, 1, 0, 1) \
    X(aa_multipoint, 1, 1, 1) \
    X(mb_multipoint, 1, 1, 1) \
    X(aa_regions, 1, 0, 63) \
    X(mb_regions, 1, 0, 63) \
    X(aa_weight_head, 50, 0, 100) \
    X(aa_weight_body, 50, 0, 100) \
    X(aa_weight_arms, 50, 0, 100) \
    X(aa_weight_hands, 50, 0, 100) \
    X(aa_weight_legs, 50, 0, 100) \
    X(aa_weight_feet, 50, 0, 100) \
    X(mb_weight_head, 50, 0, 100) \
    X(mb_weight_body, 50, 0, 100) \
    X(mb_weight_arms, 50, 0, 100) \
    X(mb_weight_hands, 50, 0, 100) \
    X(mb_weight_legs, 50, 0, 100) \
    X(mb_weight_feet, 50, 0, 100) \
    X(aa_bone_interval, 180, 80, 1000) \
    X(mb_bone_interval, 180, 80, 1000) \
    X(cargo_esp, 0, 0, 1) \
    X(cargo_distance, 300, 25, 1000) \
    X(bag_distance, 300, 25, 1000) \
    X(cargo_tier_none, 1, 0, 1) \
    X(cargo_tier_common, 1, 0, 1) \
    X(cargo_tier_uncommon, 1, 0, 1) \
    X(cargo_tier_rare, 1, 0, 1) \
    X(cargo_tier_epic, 1, 0, 1) \
    X(cargo_tier_legendary, 1, 0, 1) \
    X(cargo_tier_exotic, 1, 0, 1) \
    X(cargo_type, 0, 0, 2147483647) \
    X(cargo_mode, 1, 0, 1) \
    RR_CARGO_SETTINGS(X) \
    X(watermark, 1, 0, 1) \
    RR_ITEM_SETTINGS(X) \
    X(cargo_boxes, 1, 0, 1) \
    X(cargo_names, 1, 0, 1) \
    X(cargo_distances, 1, 0, 1) \
    X(cargo_icons, 1, 0, 1) \
    X(cargo_chams, 0, 0, 1) \
    X(cargo_box_style, 0, 0, 1) \
    X(cargo_box_fill, 0, 0, 50) \
    X(cargo_line_width, 1, 1, 4) \
    X(cargo_text_scale, 100, 75, 150) \
    X(cargo_text_bg, 32, 0, 100) \
    X(cargo_icon_scale, 100, 50, 150) \
    X(cargo_cham_opacity, 45, 5, 100) \
    X(cargo_rarity_color, 1, 0, 1) \
    X(cargo_color, 16760412, 0, 16777215) \
    X(cargo_name_color, 15856116, 0, 16777215) \
    X(cargo_distance_color, 10594984, 0, 16777215) \
    X(cargo_cham_color, 12189494, 0, 16777215) \
    BR_WEAPON_SETTINGS(X) \
    BR_BIND_SETTINGS(X)

#define BR_WEAPON_SETTINGS(X) X(no_recoil, 0, 0, 1)
#define BR_BIND_SETTINGS(X) \
    X(aa_bind_mode, 1, 0, 2) \
    X(mb_bind_mode, 0, 0, 2) \
    X(mb_key, 0, 0, 254)

typedef struct BR_Config {
    unsigned int magic, version;
#define BR_DECLARE(field, initial, minimum, maximum) int field;
    BR_SETTINGS(BR_DECLARE)
#undef BR_DECLARE
    struct { unsigned char rgb[3]; } color[BR_COLOR_COUNT];

    int menu_open;
    int telem_targets;
    unsigned aim_sample; /* Worker-owned selection ticket; never serialized. */
    int telem_game_pid;
    int telem_cham_n;
    int telem_material_state;
    int telem_material_renderers;
    int telem_material_candidates;
    int telem_material_resolved;
    int telem_material_fail;
    int telem_los_state; /* 0 off, 1 loading/stale, 2 ready */
    int telem_mb_state; /* RR_SILENT_*: actual installation status */
    int telem_overlay_capture_error;
    int telem_menu_capture_error;
    int telem_auto_loot_state;
    unsigned int telem_auto_loot_collected;
    unsigned int telem_auto_armor_replaced;
    int telem_skin[RR_SKIN_CATEGORY_COUNT];
    int telem_auto_armor_state;
    int telem_freecam_state;

#ifdef RR_PORT_DIAGNOSTICS
    int show_vehicles;
#endif
} BR_Config;

/* First bank: visible colors; second bank: individually editable occluded
   colors. Preserve the original fifteen color indices in existing profiles. */
static inline void br_color_defaults(BR_Config* config) {
    static const unsigned char palette[BR_COLOR_BASE_COUNT][3]={
        {86,168,255},{255,86,86},{120,255,140},{86,255,246},{158,158,158},
        {255,255,255},{255,255,255},{255,255,255},{255,255,255},{255,255,255},
        {255,255,255},{120,255,140},{255,176,66},{139,92,246},{124,255,88},
        {110,190,255},{255,105,105},{175,245,175},{230,230,230},
        {225,170,255},{105,255,245}};
    for(int i=0;i<BR_COLOR_BASE_COUNT;++i)for(int c=0;c<3;++c){
        config->color[i].rgb[c]=palette[i][c];
        config->color[i+BR_COLOR_BASE_COUNT].rgb[c]=(unsigned char)((palette[i][c]*45+50)/100);
    }
    {
        const unsigned char party[3]={255,150,55};
        for(int c=0;c<3;++c){
            config->color[BR_COLOR_PARTY].rgb[c]=party[c];
            config->color[BR_COLOR_PARTY_HIDDEN].rgb[c]=(unsigned char)((party[c]*45+50)/100);
        }
    }
    for(int c=0;c<3;++c)config->color[BR_COLOR_HEALTH].rgb[c]=config->color[6].rgb[c];
}

static inline int br_los_needed(const BR_Config* config) {
    return config->auto_loot || (config->aa_on && config->aa_los_on) ||
           (config->mb_on && config->mb_los_on) ||
           (config->enabled && config->visibility_colors);
}

/* Unrecognized values use the same no-rarity bucket as the loot renderer. */
static int br_loot_rarity_visible(const BR_Config* config, int rarity) {
    switch (rarity) {
        case 1: return config->loot_tier_common;
        case 2: return config->loot_tier_uncommon;
        case 3: return config->loot_tier_rare;
        case 4: return config->loot_tier_epic;
        case 5: return config->loot_tier_legendary;
        case 6: return config->loot_tier_exotic;
        default: return config->loot_tier_none;
    }
}

BR_Config* br_get(void);
int br_config_set(BR_Config* config, const char* key, int value);
int br_config_save(void);
int br_config_load(void);
int br_config_save_file(const wchar_t* path);
int br_config_load_file(const wchar_t* path);
void br_config_reset(void);
void* br_menu_window(void);
int br_menu_context_allowed(void);

int br_start_menu(void);
void br_stop_menu(void);
void br_set_menu_visible(int visible);
void br_request_toggle(void);
/* Request the overlay's normal shutdown; the mapped driver stays resident. */
void br_request_unload(void);

#ifdef __cplusplus
}
#endif
#endif
