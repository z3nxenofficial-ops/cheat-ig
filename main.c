#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <wchar.h>

#include "menu_bridge.h"
#include "rr_cargo_filter.h"
#include "rr_module.h"
#include "gpu.h"
#include "rr_window.h"
#include "rr_capture.h"
#include "rr_mem.h"
#include "rr_spawn.h"      /* Process-hide helper; success depends on the mapped driver. */

/* A focus-return event requests a rescan because scene pointers may have
 * changed while the game was inactive. The reader consumes the flag.
 */
static volatile LONG g_rescan_now = 0;
#include "rr_unity.h"
#include "rr_chain.h"
#include "rr_game.h"
#include "rr_draw.h"
#include "rr_watermark.h"
#include "rr_aim.h"
#include "rr_hitgroups.h"
#include "rr_silent.h"
#include "rr_keybind.h"
#include "rr_silent_target.h"
#include "rr_autoloot.h"
#include "rr_autoarmor.h"
#include "rr_skins.h"
#include "rr_materials.h"
#include "rr_freecam.h"
#include "rr_norecoil.h"
#include "rr_los.h"
#include "rr_visibility.h"
#include "rr_visibility_parts.h"
#include "rr_find.h"
#include "robrun_offsets.h"

#pragma comment(lib, "winmm.lib")

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

#define GAME_EXE      "ROB RUN.exe"

static HWND  g_hwnd   = NULL;
static int   g_sw = 0, g_sh = 0;
static volatile LONG g_quit = 0;
static RR_WINDOW_STATE g_window_state;
static RR_CAPTURE_STATE g_capture_state;

/* Snapshot. */

static CRITICAL_SECTION g_cs;
static RR_PLAYER g_buf[2][RR_MAX_PLAYERS];
static RR_CAMERA g_cam[2];
static int       g_nbuf[2];
static int       g_front = 0;
static unsigned  g_snapshot_seq;
static DWORD     g_snapshot_at;
static DWORD     g_snapshot_sampled_at;
static volatile LONG g_repaint_pending;
static volatile LONG g_present_retry;
static HANDLE g_present_worker;

static int       g_nrender = 0;
static RR_PLAYER g_render[RR_MAX_PLAYERS];
static RR_CAMERA g_rcam;

static volatile LONG g_game_ok = 0;
static int g_show_footer = 1;   /* status line: useful while probing, hide once it works */

/* Hotkeys can arrive through WM_HOTKEY, Raw Input, a low-level hook or
 * GetAsyncKeyState polling. Each source is logged to distinguish missing
 * input from a failed action. Held-key state and a debounce interval combine
 * duplicate deliveries into one action.
 */
static int g_hk_menu = 0, g_hk_esp = 0, g_hk_quit = 0;
static HHOOK g_kb_hook = NULL;
static DWORD g_hk_last[4] = { 0, 0, 0, 0 };
/* 1 while the physical key is held. Set when a press is acted on, cleared by
 * the release. This is what makes a held key one action instead of a stream. */
static volatile LONG g_hk_down[4] = { 0, 0, 0, 0 };
static long g_cashfind_bad;




void br_request_unload(void) {
    InterlockedExchange(&g_quit, 1);
    if (g_hwnd) PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
}

static void hk_action(int id) {
    BR_Config* b = br_get();
    if (id == 1) {
        br_request_toggle();
        (void)0;
        if (b->menu_open) g_show_footer = 1;
    } else if (id == 2) {
        b->enabled = !b->enabled;
        (void)0;
    } else if (id == 3) {
        (void)0;
        br_request_unload();
    }
}

static int vk_to_id(int vk) {
    if (vk == VK_F1) return 1;
    if (vk == VK_INSERT) return 2;
    if (vk == VK_END) return 3;
    return 0;
}

static void hk_release(int id) {
    if (id < 1 || id > 3) return;
    InterlockedExchange(&g_hk_down[id], 0);
}

static void hk_deliver(int id, const char* src) {
    DWORD now, prev, age;
    int was_down;
    if (id < 1 || id > 3) return;
    now = GetTickCount();

    /* Ignore auto-repeat while the key is down. Release clears the state;
     * a timeout recovers if the release event was lost.
     */
    was_down = (int)InterlockedCompareExchange(&g_hk_down[id], 1, 0);
    prev = (DWORD)InterlockedExchange((volatile LONG*)&g_hk_last[id], (LONG)now);
    age = now - prev;

    if (was_down && age < 2000) {
        (void)0;
        return;
    }
    /* Use an atomic exchange because input sources can run on different
     * threads. Only one caller should act on a duplicate delivery.
     */
    if (age < 300) {
        (void)0;
        return;
    }
    (void)0;
    hk_action(id);
}

/* Low-level hook: catches the key even when another process (the game) owns
 * the foreground and even when RegisterHotKey was refused. */

static LRESULT CALLBACK kb_hook_proc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)l;
        if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) {
            int id = vk_to_id((int)k->vkCode);
            if (id) PostMessageA(g_hwnd, WM_APP + 2, (WPARAM)id, 0);
        } else if (w == WM_KEYUP || w == WM_SYSKEYUP) {
            /* The release is what separates a real second press from the
             * auto-repeat stream a held key produces. Without it, holding
             * INSERT flips the ESP on and off for as long as it is held. */
            int id = vk_to_id((int)k->vkCode);
            if (id) PostMessageA(g_hwnd, WM_APP + 3, (WPARAM)id, 0);
        }
    }
    return CallNextHookEx(NULL, code, w, l);
}

static int game_focused(void) {
    return rr_window_game_focused(&g_window_state);
}

int br_menu_context_allowed(void) {
    return rr_window_context_allowed(&g_window_state, (HWND)br_menu_window(), br_get()->menu_open);
}

static void sync_game_window(void) {
    if (!g_hwnd) return;
    BR_Config* b = br_get();
    b->telem_overlay_capture_error = (int)rr_capture_update(g_hwnd, &g_capture_state, b->streamproof);
    rr_window_sync(&g_window_state, (HWND)br_menu_window(), b->menu_open);
    if (g_window_state.mode == RR_WINDOW_BOUND && !br_menu_context_allowed() && b->menu_open)
        br_set_menu_visible(0);
    if (!InterlockedCompareExchange(&g_window_state.shown, 0, 0)) {
        InterlockedExchange(&g_repaint_pending, 0);
        InterlockedExchange(&g_present_retry, 0);
    }
}

/* Raw Input: device-level delivery, independent of focus and of the async key
 * table (which some anti-cheats filter for other processes). */
static volatile LONG g_fc_mouse_x,g_fc_mouse_y;
static int raw_input_on(void) {
    RAWINPUTDEVICE devices[]={
        {1,6,RIDEV_INPUTSINK,g_hwnd},
        {1,2,RIDEV_INPUTSINK,g_hwnd},
    };
    return RegisterRawInputDevices(devices,_countof(devices),sizeof(devices[0]))?1:0;
}
static const char g_exe[] = GAME_EXE;
static char g_status[192] = "starting";

/* Cfg. */

typedef struct {
    const char* key;
    size_t offset;
    int minimum, maximum;
} CFG_INT;

#define CFG_FIELD(field, initial, minimum, maximum) { #field, offsetof(BR_Config, field), minimum, maximum },
static const CFG_INT g_cfg_ints[] = { BR_SETTINGS(CFG_FIELD) };
#undef CFG_FIELD

int br_config_set(BR_Config* b, const char* key, int value) {
    if (!strcmp(key,"cham_enemy")) key="cham_players"; /* Existing profiles. */
    for (size_t i = 0; i < sizeof(g_cfg_ints) / sizeof(g_cfg_ints[0]); ++i) {
        const CFG_INT* field = &g_cfg_ints[i];
        if (strcmp(key, field->key) != 0) continue;
        if (value < field->minimum) value = field->minimum;
        if (value > field->maximum) value = field->maximum;
        *(int*)((char*)b + field->offset) = value;
        return 1;
    }
    return 0;
}

static int cfg_path(wchar_t* path, size_t capacity) {
    DWORD length = rr_config_base(path, (DWORD)capacity);
    if (!length || length >= capacity) return 0;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return 0;
    size_t prefix = (size_t)(slash + 1 - path);
    return wcscpy_s(path + prefix, capacity - prefix, L"RobRun.cfg") == 0;
}

static int cfg_save_at(const wchar_t* path, const BR_Config* b) {
    wchar_t temp[MAX_PATH + 20];
    if (swprintf_s(temp, _countof(temp), L"%ls.%lu.tmp", path, GetCurrentProcessId()) < 0) return 0;
    FILE* f = _wfopen(temp, L"w");
    if (!f) return 0;
    fprintf(f, "# RobRun settings\naim_smoothing_scale=100\n");
    for (size_t i = 0; i < sizeof(g_cfg_ints) / sizeof(g_cfg_ints[0]); ++i) {
        const CFG_INT* field = &g_cfg_ints[i];
        if(!strcmp(field->key,"aa_aim_cal"))continue; /* Retired compatibility slot. */
        int value = *(const int*)((const char*)b + field->offset);
        fprintf(f, "%s=%d\n", field->key, value);
    }
    for (int i = 0; i < BR_COLOR_COUNT; ++i)
        fprintf(f, "color%d=%u,%u,%u,0\n", i, (unsigned)b->color[i].rgb[0],
                (unsigned)b->color[i].rgb[1], (unsigned)b->color[i].rgb[2]);
    int ok = !ferror(f);
    if (fclose(f) != 0) ok = 0;
    if (ok && MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileW(temp);
    return 0;
}

static int cfg_load_at(const wchar_t* path, BR_Config* b) {
    FILE* f = _wfopen(path, L"r");
    if (!f) return 0;
    BR_Config loaded = *b;
    /* A profile written before this feature must never inherit an enabled
       silent mode from whichever profile happened to be active before it. */
    loaded.mb_on=0;loaded.mb_fov_px=150;loaded.mb_bone=0;loaded.mb_los_on=1;
    loaded.aa_ignore_downed=loaded.aa_ignore_civilians=loaded.aa_ignore_police=1;
    loaded.mb_ignore_downed=loaded.mb_ignore_civilians=loaded.mb_ignore_police=1;
    loaded.aa_ignore_team=loaded.aa_ignore_party=loaded.mb_ignore_team=loaded.mb_ignore_party=1;
    loaded.camera_esp=loaded.camera_skip_broken=1;loaded.camera_zones=0;
    loaded.camera_distance=300;loaded.camera_zone_distance=50;
    loaded.alarm_esp=1;loaded.alarm_distance=300;
    loaded.cargo_esp=0;loaded.cargo_distance=loaded.bag_distance=300;loaded.show_dropped_loot=0;
    loaded.cargo_type=0;
    loaded.cargo_mode=-1; /* A missing key identifies profiles before the gallery. */
#define RR_CARGO_DEFAULT(field,initial,minimum,maximum) loaded.field=initial;
    RR_CARGO_SETTINGS(RR_CARGO_DEFAULT)
#undef RR_CARGO_DEFAULT
    loaded.cargo_tier_none=loaded.cargo_tier_common=loaded.cargo_tier_uncommon=loaded.cargo_tier_rare=1;
    loaded.cargo_tier_epic=loaded.cargo_tier_legendary=loaded.cargo_tier_exotic=1;
    loaded.auto_loot=0;loaded.auto_loot_epic=loaded.auto_loot_legendary=loaded.auto_loot_cash=1;
    loaded.instant_loot=0;
    loaded.no_recoil=0;
    loaded.aa_bind_mode=RR_BIND_HOLD;loaded.mb_bind_mode=RR_BIND_ALWAYS;loaded.mb_key=0;
    loaded.auto_loot_range=180;
    loaded.aa_aim_cal=100;
    loaded.aa_smooth=0;loaded.watermark=1;
    loaded.esp_box_style=loaded.esp_box_fill=loaded.esp_health_style=loaded.esp_head_style=0;
    loaded.esp_text_scale=loaded.esp_weapon_scale=100;loaded.show_status=1;
    loaded.esp_text_bg=32;
    loaded.freecam=0;loaded.freecam_speed=600;loaded.freecam_sensitivity=100;
    loaded.aa_multipoint=loaded.mb_multipoint=1;
    loaded.aa_regions=loaded.mb_regions=0;
    loaded.aa_weight_head=loaded.aa_weight_body=loaded.aa_weight_arms=50;
    loaded.aa_weight_hands=loaded.aa_weight_legs=loaded.aa_weight_feet=50;
    loaded.mb_weight_head=loaded.mb_weight_body=loaded.mb_weight_arms=50;
    loaded.mb_weight_hands=loaded.mb_weight_legs=loaded.mb_weight_feet=50;
    loaded.aa_bone_interval=loaded.mb_bone_interval=180;
    unsigned independent=0;
    BR_Config palette = {0};br_color_defaults(&palette);
    for(int i=15;i<BR_COLOR_COUNT;++i)memcpy(&loaded.color[i],&palette.color[i],sizeof(loaded.color[i]));
    unsigned char color_seen[BR_COLOR_COUNT]={0};
    int legacy_visible = -1, legacy_head = -1;
    int have_los = 0, have_bone = 0,have_smooth=0,smoothing_scale=0,saved_smooth=5;
    int have_aim_regions=0,have_silent_regions=0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!line[0] || line[0] == '#') continue;
        char* value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        if (!strncmp(line, "color", 5)) {
            char* end;
            long index = strtol(line + 5, &end, 10);
            int red, green, blue;
            if (end != line + 5 && !*end && index >= 0 && index < BR_COLOR_COUNT &&
                sscanf(value, "%d,%d,%d", &red, &green, &blue) == 3 &&
                (unsigned)red <= 255 && (unsigned)green <= 255 && (unsigned)blue <= 255) {
                loaded.color[index].rgb[0] = (unsigned char)red;
                loaded.color[index].rgb[1] = (unsigned char)green;
                loaded.color[index].rgb[2] = (unsigned char)blue;
                color_seen[index]=1;
            }
            continue;
        }
        char* end;
        long number = strtol(value, &end, 10);
        if (end == value || *end) continue;
        if(!strcmp(line,"aim_smoothing_scale")){smoothing_scale=(int)number;continue;}
        if(!strcmp(line,"aa_smooth")){saved_smooth=(int)number;have_smooth=1;continue;}
        if (!strcmp(line, "aa_visible") && (number == 0 || number == 1))
            legacy_visible = (int)number;
        else if (!strcmp(line, "aa_head") && (number == 0 || number == 1))
            legacy_head = (int)number;
        else if (br_config_set(&loaded, line, (int)number)) {
            if (!strcmp(line, "aa_los_on")) have_los = 1;
            if (!strcmp(line, "aa_bone")) have_bone = 1;
            if(!strcmp(line,"aa_regions"))have_aim_regions=1;
            if(!strcmp(line,"mb_regions"))have_silent_regions=1;
            if(!strcmp(line,"mb_show_fov"))independent|=1;
            if(!strcmp(line,"mb_dist"))independent|=2;
            if(!strcmp(line,"mb_target_clan"))independent|=4;
            if(!strcmp(line,"mb_target_police"))independent|=8;
            if(!strcmp(line,"mb_closest_first"))independent|=16;
        }
    }
    int ok = !ferror(f);
    fclose(f);
    if (ok) {
        if(have_smooth){
            int value=saved_smooth;
            if(smoothing_scale!=100&&value>0){
                static const int expanded[]={23,27,31,34,37,39,42,44,46,48};
                value=expanded[value>10?9:value-1];
            }
            br_config_set(&loaded,"aa_smooth",value);
        }
        loaded.freecam=0; /* Activation belongs to the current scene, not a saved profile. */
        if(loaded.cargo_mode<0){
            loaded.cargo_mode=loaded.cargo_tier_none&&loaded.cargo_tier_common&&loaded.cargo_tier_uncommon&&loaded.cargo_tier_rare&&
                loaded.cargo_tier_epic&&loaded.cargo_tier_legendary&&loaded.cargo_tier_exotic;
            if(loaded.cargo_type){
                for(int i=0;i<RR_CARGO_COUNT;++i)br_config_set(&loaded,rr_cargo_catalog[i].setting,
                    rr_cargo_catalog[i].key==loaded.cargo_type&&rr_cargo_matches(&loaded,rr_cargo_catalog[i].rarity,rr_cargo_catalog[i].key));
                loaded.cargo_mode=1;loaded.cargo_type=0;
            }
        }
        /* Legacy profiles acquire a dark counterpart of their own visible
           colors. Explicit occluded colors always win, including black. */
        for(int i=0;i<BR_COLOR_BASE_COUNT;++i)if(!color_seen[i+BR_COLOR_BASE_COUNT])
            for(int c=0;c<3;++c)loaded.color[i+BR_COLOR_BASE_COUNT].rgb[c]=(unsigned char)((loaded.color[i].rgb[c]*45+50)/100);
        if(!color_seen[BR_COLOR_PARTY_HIDDEN])for(int c=0;c<3;++c)
            loaded.color[BR_COLOR_PARTY_HIDDEN].rgb[c]=(unsigned char)((loaded.color[BR_COLOR_PARTY].rgb[c]*45+50)/100);
        if(!color_seen[BR_COLOR_HEALTH])memcpy(loaded.color[BR_COLOR_HEALTH].rgb,loaded.color[6].rgb,3);
        if (!have_los && legacy_visible >= 0) loaded.aa_los_on = legacy_visible;
        if (!have_bone && legacy_head >= 0) loaded.aa_bone = legacy_head ? 0 : 1;
        if(!have_aim_regions)loaded.aa_regions=(int)rr_hg_legacy_mask(loaded.aa_bone);
        if(!have_silent_regions)loaded.mb_regions=(int)rr_hg_legacy_mask(loaded.mb_bone);
        /* Older silent profiles used these aim-assist settings. Copy once
           on import; future edits and saves keep both modes independent. */
        if(!(independent&1))loaded.mb_show_fov=loaded.aa_show_fov;
        if(!(independent&2))loaded.mb_dist=loaded.aa_dist;
        if(!(independent&4))loaded.mb_target_clan=loaded.aa_target_clan;
        if(!(independent&8))loaded.mb_target_police=loaded.aa_target_police;
        if(!(independent&16))loaded.mb_closest_first=loaded.aa_closest_first;
#define BR_APPLY(field, initial, minimum, maximum) b->field = loaded.field;
        BR_SETTINGS(BR_APPLY)
#undef BR_APPLY
        memcpy(b->color, loaded.color, sizeof(b->color));
    }
    return ok;
}

int br_config_save(void) {
    wchar_t path[MAX_PATH];
    return cfg_path(path, MAX_PATH) && cfg_save_at(path, br_get());
}

int br_config_load(void) {
    wchar_t path[MAX_PATH];
    return cfg_path(path, MAX_PATH) && cfg_load_at(path, br_get());
}

int br_config_save_file(const wchar_t* path) {
    return path && cfg_save_at(path, br_get());
}

int br_config_load_file(const wchar_t* path) {
    return path && cfg_load_at(path, br_get());
}

/* Aim assist. */

static int aa_move_mouse(int dx, int dy) {
    if (!dx && !dy) return 0;
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    return SendInput(1, &in, sizeof(in))==1;
}

static int aa_clear_path(RR_V3 start, RR_V3 end) {
    return rr_los_check(start,end)==RR_LOS_CLEAR;
}

static void aa_tick(unsigned snapshot_seq,DWORD snapshot_at,int bind_active) {
    static unsigned motion_snapshot;
    static RR_AIM_INPUT input;
    static RR_ST_STATE motion;
    static uint64_t aim_world;
    static DWORD last_poll;
    static DWORD last_update;
    static uint64_t locked_addr;
    static int32_t locked_id;
    static int last_group;
    static RR_AIM_STEER steer;
    static RR_HG_CYCLE region_cycle;
    static unsigned last_region_sample;
    static DWORD last_diag;
    static DWORD last_move_diag;
    static DWORD last_input_diag;
    static DWORD last_target_diag;
    BR_Config* b = br_get();
    DWORD now = timeGetTime();
    uint64_t world=game_world_addr();
    if(world!=aim_world){
        aim_world=world;locked_addr=0;input=(RR_AIM_INPUT){0};
        rr_st_reset(&motion);motion_snapshot=0;
        steer=(RR_AIM_STEER){0};last_update=0;
        region_cycle=(RR_HG_CYCLE){0};
    }
    if(b->aa_on){
        if(motion.world!=world||motion_snapshot!=snapshot_seq){
            rr_st_observe(&motion,world,g_render,g_nrender,snapshot_at,now);motion_snapshot=snapshot_seq;
        }
    }else{rr_st_reset(&motion);motion_snapshot=0;}
    int held = b->aa_on && bind_active;
    if(b->freecam)held=0;
    if (!held) locked_addr = 0;

    /* Log aim-worker gating decisions twice per second while enabled: hold
     * key, foreground window, snapshot age and target selection.
     */
    

    if (!held || b->menu_open ||
        !game_focused() || !g_rcam.valid || !g_nrender || now - snapshot_at > 50) {
        rr_hg_cycle(&region_cycle,b,now,0,0);
        rr_draw_target(0,NULL);
        steer = (RR_AIM_STEER){0};
        input=(RR_AIM_INPUT){0};last_update=0;
        return;
    }
    /* Use coherent game frames, not a fixed 15 ms delay or stale projections. */
    if(now-last_poll<2)return;last_poll=now;
    float degrees_per_count;uint32_t frame;
    if(!game_aim_mouse_state(&degrees_per_count,&frame)){
        rr_draw_target(0,NULL);steer=(RR_AIM_STEER){0};input=(RR_AIM_INPUT){0};last_update=0;
        if(now-last_input_diag>=500){last_input_diag=now;(void)0;}
        return;
    }
    if(input.have_frame&&frame==input.frame)return;
    RR_CAMERA camera=g_rcam;
    if(!game_refresh_render_camera(&camera)||camera.frame_id!=frame)return;
    if(!rr_aim_frame_ready(&input,&camera,now))return;
    g_rcam=camera;
    DWORD elapsed=last_update?now-last_update:16;last_update=now;
    int group = b->aa_bone;
    int check_los=b->aa_los_on;
    RECT rc;
    int vw = g_sw, vh = g_sh;
    if (g_hwnd && GetClientRect(g_hwnd, &rc)) { vw = rc.right; vh = rc.bottom; }
    float cx = vw * 0.5f, cy = vh * 0.5f;
    BR_Config targeting=*b;
    targeting.aim_sample=rr_hg_cycle(&region_cycle,b,now,1,(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0);
    if(targeting.aim_sample!=last_region_sample){steer=(RR_AIM_STEER){0};last_region_sample=targeting.aim_sample;}
    RR_AIM_PICK pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, &targeting,
                                  locked_addr, locked_id, check_los ? aa_clear_path : NULL);
    if (!pick.player || (pick.player->pose_sample_at && now-pick.player->pose_sample_at>50)) {
        
        rr_draw_target(0,NULL);
        steer = (RR_AIM_STEER){0};
        return;
    }
    const RR_PLAYER* p = pick.player;
    if (!locked_addr || last_group != group) {
        steer = (RR_AIM_STEER){0};
    }
    {
        RR_V3 predicted=rr_st_age_correct(&motion,p,pick.point,group,snapshot_at,now);
        float sx,sy;
        if(game_w2s(&g_rcam,&predicted,vw,vh,&sx,&sy)){
            float dx = sx - cx, dy = sy - cy;
            if (isfinite(dx) && isfinite(dy) &&
                (!check_los || aa_clear_path(g_rcam.pos, predicted))) {
                pick.dx = dx;
                pick.dy = dy;
                pick.point = predicted;
            }
        }
    }
    rr_draw_target(0,&pick.point);
    locked_addr = p->addr;
    locked_id = p->id;
    last_group = group;
    int mx, my;
    rr_aim_track_step(&steer,pick.point,&g_rcam,b->aa_smooth,degrees_per_count,elapsed,&mx,&my);
    if ((mx || my)&&now-last_move_diag>=250){
        last_move_diag=now;
        (void)0;
    }
    if(mx||my){
        if(aa_move_mouse(mx,my))rr_aim_input_sent(&input,&g_rcam,now);
        else if(now-last_input_diag>=500){last_input_diag=now;(void)0;}
    }
}

static void mb_tick(DWORD snapshot_at,int bind_active) {
    static DWORD last_update,retry_at;
    static int previous_status;
    static RR_AL_CONTROLLER loot;
    static RR_ARMOR_CONTROLLER armor;
    static RR_ARMOR_SCAN armor_scan;
    static DWORD armor_at;
    static RR_AL_SCAN scan;
    static DWORD loot_at;
    static RR_INPUT_USE use;
    static RR_FC_FLIGHT flight;
    static uint64_t flight_world;
    static DWORD flight_at;
    static RR_ST_STATE targeting_state;
    static RR_HG_CYCLE region_cycle;
    BR_Config* b=br_get();DWORD now=timeGetTime();
    int view_reserved=0;
    view_reserved=b->freecam;
    if(!b->freecam){
        b->telem_freecam_state=rr_freecam_disable();flight.valid=0;flight_at=now;
        InterlockedExchange(&g_fc_mouse_x,0);InterlockedExchange(&g_fc_mouse_y,0);
    }
    if(!b->mb_on||!bind_active||view_reserved){rr_st_reset(&targeting_state);rr_hg_cycle(&region_cycle,b,now,0,0);rr_draw_target(1,NULL);}
    if((!b->mb_on||!bind_active)&&!b->auto_loot&&!b->auto_armor&&!view_reserved&&!loot.active_valid&&!loot.stopping){
        armor.pending=armor.seen_equipped=0;armor_at=0;
        rr_al_clear_active(&loot);memset(&scan,0,sizeof(scan));use=(RR_INPUT_USE){0};loot_at=0;
        b->telem_auto_loot_state=RR_AL_OFF;
        b->telem_mb_state=rr_silent_disable();
        previous_status=RR_SILENT_OFF;retry_at=0;return;
    }
    if(now-last_update<8)return;
    last_update=now;
    if(retry_at&&(LONG)(now-retry_at)<0)return;
    rr_draw_target(1,NULL);
    RR_SILENT_SOURCE source={0};
    int have_source=game_silent_source(&source),valid=0;
    int firing=rr_input_shot_pending(have_source?&source:NULL);
    float yaw=0,pitch=0;
    if(b->mb_on&&bind_active&&!view_reserved&&have_source&&!b->menu_open&&game_focused()&&g_rcam.valid&&
       g_nrender&&now-snapshot_at<=50){
        RR_CAMERA camera=g_rcam;BR_Config targeting;
        rr_aim_config(b,1,&targeting);
        if(game_refresh_render_camera(&camera)){
            RECT rc;int width=g_sw,height=g_sh;
            if(g_hwnd&&GetClientRect(g_hwnd,&rc)){width=rc.right;height=rc.bottom;}
            now=timeGetTime();
            if(targeting_state.world!=source.world)region_cycle=(RR_HG_CYCLE){0};
            rr_st_observe(&targeting_state,source.world,g_render,g_nrender,snapshot_at,now);
            targeting.aim_sample=rr_hg_cycle(&region_cycle,&targeting,now,1,firing);
            RR_AIM_PICK pick=rr_st_pick(&targeting_state,g_render,g_nrender,&camera,width,height,&targeting,
                                       snapshot_at,now,1,b->mb_los_on?aa_clear_path:NULL);
            if(pick.player){
                valid=rr_silent_angles(camera.pos,pick.point,&yaw,&pitch);
                if(valid)rr_draw_target(1,&pick.point);
            }
        }else {rr_st_reset(&targeting_state);rr_hg_cycle(&region_cycle,&targeting,now,0,0);}
    }else {rr_st_reset(&targeting_state);rr_hg_cycle(&region_cycle,b,now,0,0);}
    int focused=game_focused();
    int allowed=have_source&&!b->menu_open&&focused&&now-snapshot_at<=50;
    const RR_PLAYER* local=NULL;
    for(int i=0;i<g_nrender;++i)if(g_render[i].valid&&g_render[i].local==RR_LOCAL_CONFIRMED){local=&g_render[i];break;}
    int manual=(GetAsyncKeyState('E')&0x8000)||(GetAsyncKeyState(VK_LBUTTON)&0x8000);
    int alive_allowed=allowed&&local&&!local->dead&&local->downed==0&&!local->inveh&&!local->hidden_in_object&&!view_reserved;
    allowed=alive_allowed&&!manual;
    RR_INPUT_USE armor_use={0};
    int armor_allowed=alive_allowed&&!(GetAsyncKeyState('E')&0x8000)&&!loot.active_valid&&!loot.stopping;
    unsigned armor_pause=(!have_source?1u:0)| (b->menu_open?2u:0)|(!focused?4u:0)|
        (now-snapshot_at>50?8u:0)|(!local?16u:0)|(local&&local->dead?32u:0)|
        (local&&local->downed!=0?64u:0)|(local&&local->inveh?128u:0)|
        (local&&local->hidden_in_object?256u:0)|((GetAsyncKeyState('E')&0x8000)?512u:0)|
        ((loot.active_valid||loot.stopping)?1024u:0)|(view_reserved?2048u:0);
    if(b->auto_armor&&armor_allowed){
        if(!armor_at||now-armor_at>=125){game_autoarmor_scan(local,&armor_scan);armor_at=now;}
        armor_use=rr_armor_tick(&armor,&armor_scan,now,rr_input_use_consumed(),1,1);
    }else{
        rr_armor_tick(&armor,have_source&&local&&!local->dead?&armor_scan:NULL,now,rr_input_use_consumed(),b->auto_armor,0);armor_at=0;
    }
    b->telem_auto_armor_replaced=armor.confirmed;
    b->telem_auto_armor_state=!b->auto_armor?0:!armor_allowed?2:!armor_scan.valid?5:armor.pending?4:
        armor_scan.equipped&&!rr_armor_usable(armor_scan.amount,armor_scan.durability,armor_scan.max_durability)&&!armor_scan.candidate?3:1;
    if(manual){
        /* Yield ownership as well as the wire command: a later automatic stop
           must not cancel an interaction the player just started manually. */
        rr_al_clear_active(&loot);loot.stopping=0;use=(RR_INPUT_USE){0};loot_at=0;
        loot.status=b->auto_loot?RR_AL_PAUSED:RR_AL_OFF;
    }else if((b->auto_loot&&allowed&&!armor.pending)||((loot.active_valid||loot.stopping)&&have_source&&local)){
        if(!loot_at||now-loot_at>=125){
            game_autoloot_scan(local,b->auto_loot_range,&scan);loot_at=timeGetTime();
            if(scan.valid){
                RR_V3 start=local->head;
                for(int i=0;i<scan.items;++i){RR_V3 end=scan.item[i].pos;end.y+=.2f;
                    if(rr_los_check(start,end)!=RR_LOS_CLEAR)scan.item[i].start=0;}
            }
            use=rr_al_tick(&loot,b,&scan,loot_at,rr_input_use_consumed(),allowed);
        }
    }else{
        use=rr_al_tick(&loot,b,have_source?&scan:NULL,now,rr_input_use_consumed(),0);loot_at=0;
        loot.status=b->auto_loot?RR_AL_PAUSED:RR_AL_OFF;
    }
    b->telem_auto_loot_state=loot.status;b->telem_auto_loot_collected=loot.confirmed;
    RR_FC_SOURCE free_source={0};int fly=0;
    if(b->freecam){
        if(!have_source||!local||local->dead||local->downed!=0||local->inveh||local->hidden_in_object||now-snapshot_at>100||
           (flight.valid&&flight_world!=source.world)||!game_freecam_source(&free_source)){
            b->freecam=0;flight.valid=0;b->telem_freecam_state=RR_SILENT_UNAVAILABLE;rr_freecam_disable();
        }else{
            if(!flight.valid){RR_CAMERA camera=g_rcam;game_refresh_render_camera(&camera);
                rr_fc_begin(&flight,&camera);flight_world=source.world;flight_at=now;
                InterlockedExchange(&g_fc_mouse_x,0);InterlockedExchange(&g_fc_mouse_y,0);}
            if(!flight.valid){b->freecam=0;b->telem_freecam_state=RR_SILENT_UNAVAILABLE;}
            if(flight.valid){
                LONG dx=InterlockedExchange(&g_fc_mouse_x,0),dy=InterlockedExchange(&g_fc_mouse_y,0);
                float speed=b->freecam_speed*.01f;
                if(GetAsyncKeyState(VK_SHIFT)&0x8000)speed*=4;
                if(GetAsyncKeyState(VK_MENU)&0x8000)speed*=.25f;
                rr_fc_step(&flight,(now-flight_at)*.001f,(float)dx,(float)dy,
                    (float)(((GetAsyncKeyState('W')&0x8000)!=0)-((GetAsyncKeyState('S')&0x8000)!=0)),
                    (float)(((GetAsyncKeyState('D')&0x8000)!=0)-((GetAsyncKeyState('A')&0x8000)!=0)),
                    (float)(((GetAsyncKeyState(VK_SPACE)&0x8000)!=0)-((GetAsyncKeyState(VK_CONTROL)&0x8000)!=0)),
                    speed,b->freecam_sensitivity*.01f,!b->menu_open&&game_focused());flight_at=now;fly=1;
            }
        }
    }
    RR_INPUT_USE input_use=armor_use.command?armor_use:use;if(fly)input_use=(RR_INPUT_USE){0,0,0,1};
    int status=rr_input_update(have_source?&source:NULL,valid&&!fly,b->mb_on&&bind_active&&!fly,yaw,pitch,
                               input_use.command||input_use.freeze?&input_use:NULL);
    if(fly){
        int camera_status=status==RR_SILENT_READY?rr_freecam_update(&free_source,flight.position,rr_fc_rotation(&flight)):status;
        b->telem_freecam_state=camera_status;
        if(camera_status!=RR_SILENT_READY){b->freecam=0;flight.valid=0;rr_freecam_disable();rr_input_update(have_source?&source:NULL,0,0,0,0,NULL);}
    }
    b->telem_mb_state=b->mb_on?status:RR_SILENT_OFF;
    if(b->auto_loot&&status!=RR_SILENT_READY)b->telem_auto_loot_state=RR_AL_UNAVAILABLE;
    if(b->auto_armor&&status!=RR_SILENT_READY)b->telem_auto_armor_state=5;
    retry_at=status==RR_SILENT_READY?0:now+1000;
}

/* Threads. */

/* Exit the overlay without requesting driver unload or process relinking.
 * rr_drv_close() closes this client handle only. The mapped driver remains
 * resident; the current hide implementation leaves its detached list entry
 * self-linked. This behavior is not a general guarantee of kernel safety.
 */
static void overlay_exit(int code) {
    rr_norecoil_stop();
    rr_materials_shutdown();
    rr_freecam_stop();
    rr_silent_stop();
    br_config_save();
    ExitProcess((UINT)code);
}

static DWORD WINAPI ReadThread(LPVOID p) {
    (void)p;
    timeBeginPeriod(1);
    int tick = 0;
    int dead_ticks = 0;
    int game_gone = 0;
    /* Measure snapshot construction separately from time since publication.
     * g_snapshot_at is stamped after sampling, so a fresh publication can still
     * contain data that took a long time to collect.
     */
    DWORD snap_started = 0, rate_t0 = 0, last_snap_ms = 0,last_init=0;
    int rate_n = 0, last_hz = 0;
    /* The snapshot grew with the skinned mesh; keeping two full player arrays
       on this thread's 1 MiB stack leaves too little room for rig traversal. */
    static RR_PLAYER tmp[RR_MAX_PLAYERS];
    static RR_VIS_CACHE visibility_cache;
    static RR_PART_VIS_CACHE part_visibility_cache;
    for (;;) {
        /* The game can start after the overlay, or restart mid-session: keep
         * trying to attach so the tool recovers instead of reporting a
         * permanent "game not found". */
        if (g_rr_pid == 0) {
            if (rr_drv_open()) rr_attach(GAME_EXE);
            if (g_rr_pid) { game_init(); }
        }
        if (InterlockedCompareExchange(&g_quit, 0, 0)) break;

        
        RR_CAMERA cam;
        memset(&cam, 0, sizeof(cam));
        int n = 0;
        snap_started = timeGetTime();
        __try {
            n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            (void)0;
            n = 0;
        }
        {
            DWORD finished = timeGetTime();
            last_snap_ms = finished - snap_started;
            if (!rate_t0) rate_t0 = finished;
            ++rate_n;
            if (finished - rate_t0 >= 1000) {
                last_hz = (int)((rate_n * 1000u) / (finished - rate_t0));
                rate_n = 0;
                rate_t0 = finished;
            }
        }

        /* Returning focus requests a probe even with a live worker. It must not
         * be consumed and discarded just because discovery already started. */
        if (InterlockedExchange(&g_rescan_now, 0)) {
            if(game_discovery_active())game_request_refresh();
            else {game_init();last_init=timeGetTime();n=game_snapshot(tmp,RR_MAX_PLAYERS,&cam);}
        }
        /* Check the image signature for attachment liveness. Three failed checks
         * trigger reattachment while tolerating a brief read failure.
         */
        if ((tick % 20) == 0) {
            uint8_t mz[2];
            uint64_t img = rr_image_base();
            if (img && rr_read(img, mz, sizeof(mz))) {
                dead_ticks = 0;
            } else if (++dead_ticks >= 3) {
                dead_ticks = 0;
                /* Clear first: if the relaunch has not happened yet, the attach
                 * below fails and the loop at the top of this function takes
                 * over, so the stale anchors must already be gone by then. */
                (void)0;
                game_reattach_reset();
                if (rr_attach(g_exe)) {
                    (void)0;
                    game_init();
                    n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
                } else {
                    g_rr_pid = 0;   /* the attach loop at the loop head retries */
                }
            }
        }
        /* Close after two successful process snapshots omit the game. Enumeration
         * errors are handled separately so they do not count as confirmed exits.
         */
        if ((tick % 240) == 0 && g_rr_pid) {
            if (rr_process_visible(g_rr_pid) == 0) {
                if (++game_gone >= 2) {
                    (void)0;
                    overlay_exit(0);
                }
            } else {
                game_gone = 0;
            }
        }
        if (!game_discovery_active() && timeGetTime()-last_init>=500 &&
            (n == 0 || !cam.valid || game_world_addr() == 0)) {
            last_init=timeGetTime();
            game_init();
            n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
        }

        uint64_t visibility_world=game_world_addr(),visibility_revision=rr_los_revision();
        rr_visibility_bind(&visibility_cache,visibility_world,visibility_revision);
        rr_visibility_parts_bind(&part_visibility_cache,visibility_world,visibility_revision);
        rr_visibility_update(&visibility_cache,tmp,n,&cam,visibility_world,timeGetTime(),
                             visibility_revision&&br_get()->enabled&&br_get()->visibility_colors,rr_los_check);
        {
            BR_Config* cfg=br_get();float range=(float)cfg->max_distance/100.0f;
            int overlay_chams=cfg->cham_on&&!cfg->cham_native;
            if(!overlay_chams&&cfg->skel_distance>0&&(!(range>0)||range>(float)cfg->skel_distance/100.0f))
                range=(float)cfg->skel_distance/100.0f;
            rr_visibility_parts_update(&part_visibility_cache,tmp,n,&cam,visibility_world,timeGetTime(),
                visibility_revision&&cfg->enabled&&cfg->visibility_colors&&(overlay_chams||cfg->show_skeleton),range,rr_los_check);
        }
        if(rr_los_revision()!=visibility_revision){
            /* Do not publish colors assembled from two different captures. */
            rr_visibility_update(&visibility_cache,tmp,n,&cam,visibility_world,timeGetTime(),0,rr_los_check);
            rr_visibility_parts_update(&part_visibility_cache,tmp,n,&cam,visibility_world,timeGetTime(),0,0,rr_los_check);
        }
        {game_instant_loot_tick(br_get()->instant_loot);game_skins_tick();rr_materials_tick(tmp,n);}
        EnterCriticalSection(&g_cs);
        int back = g_front ^ 1;
        memcpy(g_buf[back], tmp, sizeof(RR_PLAYER) * (size_t)n);
        g_nbuf[back] = n;
        g_cam[back] = cam;
        g_front = back;
        ++g_snapshot_seq;
        g_snapshot_at = timeGetTime();
        g_snapshot_sampled_at = snap_started;
        LeaveCriticalSection(&g_cs);

        InterlockedExchange(&g_game_ok, n > 0);
        
        if (n > 0 && !br_get()->menu_open) g_show_footer = 0;   /* it was only a probe aid */
        if ((tick % 250) == 0) {
            char st[192];
            game_status(st, sizeof(st));
            EnterCriticalSection(&g_cs);
            snprintf(g_status, sizeof(g_status), "%s players=%d", st, n);
            LeaveCriticalSection(&g_cs);
            BR_Config* b = br_get();
            b->telem_game_pid = (int)g_rr_pid;
        }
        tick++;

        /* 1 ms tick: a high-resolution waitable timer gives ~1 ms periods
         * without the CPU cost of a spin loop (Sleep(1) lands at ~1.6 ms). */
        {
            static HANDLE tick_timer;
            if (!tick_timer) {
                tick_timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
                if (!tick_timer) tick_timer = CreateWaitableTimerW(NULL, FALSE, NULL);
                LARGE_INTEGER due;
                due.QuadPart = -10000;            /* 1 ms */
                SetWaitableTimer(tick_timer, &due, 1, NULL, NULL, FALSE);
            }
            WaitForSingleObject(tick_timer, 3);
        }
    }
    return 0;
}

/* Only settings need a signature; snapshots are sampled at presentation time. */
static uint64_t visual_settings_signature(void) {
    BR_Config* b = br_get();
    uint64_t h = 1469598103934665603ULL;
#define MIX_SETTING(field, initial, minimum, maximum) h ^= (uint32_t)b->field; h *= 1099511628211ULL;
    BR_SETTINGS(MIX_SETTING)
#undef MIX_SETTING
    for (int i = 0; i < BR_COLOR_COUNT; ++i)
        for (int c = 0; c < 3; ++c) { h ^= b->color[i].rgb[c]; h *= 1099511628211ULL; }
    h ^= (unsigned)b->menu_open;
    return h;
}
static int KeyPressed(int vk, int* was) {
    int down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    int hit = down && !*was;
    *was = down;
    return hit;
}

static DWORD WINAPI RenderThread(LPVOID p) {
    (void)p;
    timeBeginPeriod(1);
    int k_f1 = 0, k_ins = 0, k_end = 0;
    int k_f6 = 0;
    for (;;) {
        if (InterlockedCompareExchange(&g_quit, 0, 0)) break;
        if (KeyPressed(VK_F1, &k_f1)) hk_deliver(1, "poll");
        if (KeyPressed(VK_INSERT, &k_ins)) hk_deliver(2, "poll");
        if (KeyPressed(VK_END, &k_end)) { hk_deliver(3, "poll"); break; }

        BR_Config* b = br_get();
        if(KeyPressed(VK_F6,&k_f6)&&game_focused()&&!b->menu_open)b->freecam=!b->freecam;
        int needs_aim = (b->aa_on||b->mb_on||b->auto_loot||b->auto_armor);
        if(b->freecam)needs_aim=1;
        EnterCriticalSection(&g_cs);
        int count = g_nbuf[g_front];
        if (count < 0) count = 0;
        if (count > RR_MAX_PLAYERS) count = RR_MAX_PLAYERS;
        unsigned snapshot_seq=g_snapshot_seq;
        DWORD snapshot_at = g_snapshot_at;
        /* The input worker keeps its existing cadence. Rendering takes its own
         * latest snapshot in WM_PAINT, so an inactive input feature needs no copy. */
        g_nrender = needs_aim ? count : 0;
        if (needs_aim) memcpy(g_render, g_buf[g_front], sizeof(RR_PLAYER) * (size_t)count);
        g_rcam = g_cam[g_front];
        LeaveCriticalSection(&g_cs);
         {
            static DWORD recoil_at;static int recoil_state=-1;
            DWORD recoil_now=GetTickCount();
            if(recoil_now-recoil_at>=8){
                recoil_at=recoil_now;RR_NR_SOURCE source={0};
                int state=b->no_recoil?rr_norecoil_update(game_norecoil_source(&source)?&source:NULL):rr_norecoil_disable();
                if(state!=recoil_state){(void)0;recoil_state=state;}
            }
            int aim_active=b->aa_on&&(GetAsyncKeyState(b->aa_key)&0x8000),silent_active=b->mb_on;
            static RR_BIND_STATE aim_bind,silent_bind;
            int bind_allowed=game_focused()&&!b->menu_open&&!b->freecam;uint64_t bind_world=game_world_addr();
            aim_active=rr_bind_active(&aim_bind,b->aa_on,b->aa_bind_mode,b->aa_key,b->aa_key&&(GetAsyncKeyState(b->aa_key)&0x8000),bind_allowed,bind_world);
            silent_active=rr_bind_active(&silent_bind,b->mb_on,b->mb_bind_mode,b->mb_key,b->mb_key&&(GetAsyncKeyState(b->mb_key)&0x8000),bind_allowed,bind_world);
            __try { aa_tick(snapshot_seq,snapshot_at,aim_active);mb_tick(snapshot_at,silent_active); }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                br_get()->freecam=0;rr_freecam_disable();
                rr_draw_target(0,NULL);rr_draw_target(1,NULL);
                rr_silent_disable();(void)0;
            }
        }
        Sleep(needs_aim||b->no_recoil ? 1 : 8);
    }
    timeEndPeriod(1);
    return 0;
}

/* Presentation must not wait for inventory/aim/input work. Only this worker
   consumes the compositor grant; the window thread remains the sole renderer. */
static DWORD WINAPI PresentationThread(LPVOID unused) {
    (void)unused;timeBeginPeriod(1);
    LARGE_INTEGER frequency,clock;QueryPerformanceFrequency(&frequency);
    LONGLONG deadline=0,period=frequency.QuadPart/60;
    DWORD display_at=0,last_post=0;uint64_t last_settings=0;
    HANDLE timer=CreateWaitableTimerExW(NULL,NULL,0x2,TIMER_ALL_ACCESS);
    if(!timer)timer=CreateWaitableTimerW(NULL,FALSE,NULL);
    while(!InterlockedCompareExchange(&g_quit,0,0)){
        BR_Config* b=br_get();
        if (!InterlockedCompareExchange(&g_window_state.shown, 0, 0) || !rr_window_render_allowed(&g_window_state)) {
            deadline=0;Sleep(16);
            continue;
        }
        EnterCriticalSection(&g_cs);int count=g_nbuf[g_front];LeaveCriticalSection(&g_cs);
        DWORD now = timeGetTime();
        if(!display_at||now-display_at>=2000){
            MONITORINFOEXW monitor;memset(&monitor,0,sizeof(monitor));monitor.cbSize=sizeof(monitor);
            DEVMODEW mode;memset(&mode,0,sizeof(mode));mode.dmSize=sizeof(mode);
            int hz=60;
            if(GetMonitorInfoW(MonitorFromWindow(g_hwnd,MONITOR_DEFAULTTONEAREST),(MONITORINFO*)&monitor)&&
               EnumDisplaySettingsW(monitor.szDevice,ENUM_CURRENT_SETTINGS,&mode)&&mode.dmDisplayFrequency>1)hz=(int)mode.dmDisplayFrequency;
            if(hz<30)hz=30;if(hz>120)hz=120;period=frequency.QuadPart/hz;display_at=now;
        }
        QueryPerformanceCounter(&clock);
        if(deadline>clock.QuadPart){
            if(timer){LARGE_INTEGER due;due.QuadPart=-(deadline-clock.QuadPart)*10000000/frequency.QuadPart;
                if(!due.QuadPart)due.QuadPart=-1;SetWaitableTimer(timer,&due,0,NULL,NULL,FALSE);WaitForSingleObject(timer,34);}
            else Sleep(1);
            continue;
        }
        uint64_t settings = visual_settings_signature();
        int active = (b->enabled && count > 0) || b->menu_open || g_show_footer;
        int due = active || settings != last_settings || now - last_post >= 200 ||
                  InterlockedCompareExchange(&g_present_retry, 0, 0);
        if (g_hwnd && due && !InterlockedCompareExchange(&g_repaint_pending, 0, 0) &&
            (!gpu_ready() || gpu_wait_frame(8))) {
            if (InterlockedCompareExchange(&g_quit, 0, 0)) break;
            InterlockedExchange(&g_repaint_pending, 1);
            if (PostMessageA(g_hwnd, WM_APP + 1, 0, 0)) {
                last_settings = settings;
                last_post = timeGetTime();
                QueryPerformanceCounter(&clock);deadline=clock.QuadPart+period;
            } else {
                InterlockedExchange(&g_repaint_pending, 0);
            }
        }
        Sleep(active ? 1 : 16);
    }
    if(timer)CloseHandle(timer);
    timeEndPeriod(1);
    return 0;
}

/* Window. */

static LRESULT CALLBACK OverlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    (void)l;
    switch (m) {
    case WM_TIMER:
        if (w == 18) sync_game_window();
        return 0;
    case RR_WM_WINDOW_SYNC:
        sync_game_window();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
    case WM_SETFOCUS:
        /* Request discovery when focus returns so changed world/camera pointers
         * can be checked again.
         */
        InterlockedExchange(&g_rescan_now, 1);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_APP + 1:
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_HOTKEY:
        hk_deliver((int)w, "hotkey");
        return 0;
    case WM_APP + 2:                      /* from the low-level hook */
        hk_deliver((int)w, "hook");
        return 0;
    case WM_APP + 3:                      /* key released (low-level hook) */
        hk_release((int)w);
        return 0;
    case WM_INPUT: {                      /* device-level keyboard */
        static BYTE buf[128];
        UINT size = sizeof(buf);
        if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
            RAWINPUT* ri = (RAWINPUT*)buf;
            if (ri->header.dwType == RIM_TYPEKEYBOARD) {
                const RAWKEYBOARD* kb = &ri->data.keyboard;
                int id = vk_to_id((int)kb->VKey);
                if (id && (kb->Flags & RI_KEY_BREAK)) hk_release(id);
                else if (id) hk_deliver(id, "raw");
            }
            else if(ri->header.dwType==RIM_TYPEMOUSE&&br_get()->freecam&&game_focused()&&!br_get()->menu_open&&
                     !(ri->data.mouse.usFlags&MOUSE_MOVE_ABSOLUTE)){
                InterlockedExchangeAdd(&g_fc_mouse_x,ri->data.mouse.lLastX);
                InterlockedExchangeAdd(&g_fc_mouse_y,ri->data.mouse.lLastY);
            }
        }
        return DefWindowProc(h, m, w, l);
    }
    case WM_PAINT: {
        DWORD paint_started=timeGetTime(),paint_sampled=0;
        PAINTSTRUCT ps;
        if (!InterlockedCompareExchange(&g_window_state.shown, 0, 0) || !rr_window_render_allowed(&g_window_state)) {
            BeginPaint(h, &ps); EndPaint(h, &ps);
            InterlockedExchange(&g_repaint_pending, 0);
            return 0;
        }
        static RR_PLAYER paint_players[RR_MAX_PLAYERS];
        RR_CAMERA paint_camera;
        int paint_count;
        EnterCriticalSection(&g_cs);
        paint_count = g_nbuf[g_front];
        if (paint_count < 0) paint_count = 0;
        if (paint_count > RR_MAX_PLAYERS) paint_count = RR_MAX_PLAYERS;
        memcpy(paint_players, g_buf[g_front], sizeof(RR_PLAYER) * (size_t)paint_count);
        paint_camera = g_cam[g_front];
        paint_sampled = g_snapshot_sampled_at;
        LeaveCriticalSection(&g_cs);
        HDC hdc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        int vw = rc.right - rc.left, vh = rc.bottom - rc.top;
        if (vw > 0 && vh > 0) {
            if (!gpu_ready() && !gpu_init(h, vw, vh)) {
                MessageBoxA(NULL, "GPU backend unavailable (D3D11/DComp)", "RobRun", 0);
                EndPaint(h, &ps);
                InterlockedExchange(&g_repaint_pending, 0);
                return 0;
            }
            gpu_size(vw, vh);
            __try {
                gpu_begin();

                /* Target creation/resize can stall on a slower GPU. Read the
                 * final camera after that work, immediately before projection. */
                if(!game_refresh_render_camera(&paint_camera))paint_camera.valid=0;

                __try { draw_esp(paint_players, paint_count, &paint_camera, vw, vh); }
                __except (EXCEPTION_EXECUTE_HANDLER) { (void)0; }

                rr_watermark_draw(vw,vh);


                /* footer: state, so an empty screen says *why* it is empty */
                if (g_show_footer) {
                    gpu_font(11.0f);
                    char line[256];
                    snprintf(line, sizeof(line), "ROB RUN  %s", g_status);
                    r_text(12.0f, (float)vh - 18.0f, line, RARGB(170, 170, 170, 170),
                           RT_LEFT | RT_OUTLINE);
                }
                {
                    int presented = gpu_present();
                    InterlockedExchange(&g_present_retry, !presented);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                (void)0;
                InterlockedExchange(&g_present_retry, 1);
            }
        }
        EndPaint(h, &ps);
        InterlockedExchange(&g_repaint_pending, 0);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProc(h, m, w, l);
}


int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hPrev; (void)nShow;
    while (lpCmd && (*lpCmd == ' ' || *lpCmd == '\t')) ++lpCmd;
    if (lpCmd && *lpCmd) {
        MessageBoxA(NULL, "Start RobRun without command-line arguments.",
                    "RobRun", MB_OK | MB_ICONERROR);
        return ERROR_BAD_ARGUMENTS;
    }
    HANDLE instance = CreateMutexW(NULL, FALSE, L"Local\\RobRunSingleInstance");
    DWORD instance_error = GetLastError();
    if (!instance) {
        MessageBoxA(NULL, "Could not create the application instance lock.", "RobRun", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (instance_error == ERROR_ALREADY_EXISTS) {
        CloseHandle(instance);
        MessageBoxA(NULL, "RobRun is already running. Press End to close the existing instance.",
                    "RobRun", MB_OK | MB_ICONWARNING);
        return 0;
    }
    g_window_state.mode = RR_WINDOW_BOUND;
    if (!rr_attach(GAME_EXE)) {
        CloseHandle(instance);
        MessageBoxA(NULL, "ROB RUN is not running.", "RobRun", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!rr_drv_open()) {
        CloseHandle(instance);
        MessageBoxA(NULL, "The kernel backend is unavailable. Prepare the existing driver backend before starting RobRun.",
                    "RobRun", MB_OK | MB_ICONERROR);
        return 2;
    }
    (void)rr_hide_my_process();
    g_sw = GetSystemMetrics(SM_CXSCREEN);
    g_sh = GetSystemMetrics(SM_CYSCREEN);
    InitializeCriticalSection(&g_cs);
    br_get();
    br_config_load();
    snprintf(g_status, sizeof(g_status), "starting - discovering world...");
    br_set_menu_visible(0);
    if (br_start_menu() != 0) {
        rr_drv_close();
        CloseHandle(instance);
        return 3;
    }

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "RobRunOverlay";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    g_hwnd = CreateWindowExA(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        wc.lpszClassName, "RobRun", WS_POPUP, 0, 0, g_sw, g_sh,
        NULL, NULL, hInst, NULL);
    if (!g_hwnd) {
        br_stop_menu();
        rr_drv_close();
        CloseHandle(instance);
        return 4;
    }
    if (InterlockedCompareExchange(&g_quit, 0, 0)) PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
    SetLayeredWindowAttributes(g_hwnd, 0, 255, LWA_ALPHA);
    rr_window_init(&g_window_state, g_hwnd, g_rr_pid, RR_WINDOW_BOUND);
    sync_game_window();
    g_hk_menu = RegisterHotKey(g_hwnd, 1, MOD_CONTROL | MOD_NOREPEAT, VK_F1) ? 1 : 0;
    g_hk_esp = RegisterHotKey(g_hwnd, 2, MOD_CONTROL | MOD_NOREPEAT, VK_INSERT) ? 1 : 0;
    g_hk_quit = RegisterHotKey(g_hwnd, 3, MOD_CONTROL | MOD_NOREPEAT, VK_END) ? 1 : 0;
    g_kb_hook = SetWindowsHookExW(WH_KEYBOARD_LL, kb_hook_proc, GetModuleHandleW(NULL), 0);
    SetTimer(g_hwnd, 18, 125, NULL);
    raw_input_on();
    rr_los_start();
    CreateThread(NULL, 0, ReadThread, NULL, 0, NULL);
    CreateThread(NULL, 0, RenderThread, NULL, 0, NULL);
    g_present_worker = CreateThread(NULL, 0, PresentationThread, NULL, 0, NULL);

    MSG msg;
    BOOL received;
    while ((received = GetMessage(&msg, NULL, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    InterlockedExchange(&g_quit, 1);
    if (g_present_worker) {
        WaitForSingleObject(g_present_worker, 1000);
        CloseHandle(g_present_worker);
        g_present_worker = NULL;
    }
    rr_freecam_stop();
    game_skins_shutdown();
    rr_norecoil_stop();
    rr_materials_shutdown();
    rr_silent_stop();
    rr_window_destroy(&g_window_state);
    br_stop_menu();
    br_config_save();
    rr_los_stop();
    rr_drv_close();
    CloseHandle(instance);
    return received < 0 ? 1 : 0;
}
