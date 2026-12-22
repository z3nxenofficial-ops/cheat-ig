/* rr_game.c - Discover live ROB RUN objects and build render snapshots.
 *
 * The preferred roster comes from the active world dictionary. Bounded
 * instance scans provide a fallback when anchors cannot be resolved. A
 * background worker refreshes the roster and world caches; the sampling path
 * copies published entries under a lock, then reads transforms and rigs.
 *
 * Managed field offsets come from the generated headers. Native transforms,
 * generic wrappers and camera layouts use separately checked assumptions.
 * All cached addresses must be validated after scene or process changes.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <stdlib.h>

#include "rr_mem.h"
#include "rr_user_range.h"
#include "rr_unity.h"
#include "rr_chain.h"
#include "menu_bridge.h"
#include "rr_game.h"
#include "robrun_offsets.h"
#include "robrun_sdk_offsets.h"
#include "rr_cham_model.h"
#include "rr_rig_map.h"
#include "rr_pose_gate.h"
#include "rr_cham_coherence.h"
#include "rr_world_marker_select.h"
#include "rr_hiding.h"
#include "rr_security_camera.h"
#include "rr_security_alarm.h"
#include "rr_cargo_bags.h"
#include "rr_autoloot_read.h"
#include "rr_instant_loot.h"
#include "rr_autoarmor.h"
#include "rr_life.h"
#include "rr_skins.h"
#include "rr_materials.h"
#include "rr_material_native.h"
#include "rr_armor_native.h"
#include "rr_native_offsets.h"
#include "rr_freecam.h"
#include "rr_norecoil.h"
#include "rr_social_read.h"
#include "rr_camera_state.h"
#include "rr_camera_native.h"
static int game_stopping(void){return 0;}
static int game_wait_stop(DWORD delay){Sleep(delay);return 0;}

/* These fields are read as packed XYZ triples below. A new SDK layout must
 * fail compilation rather than silently keep using a twelve-byte read. */
#if RR_OFF_POS_Y != RR_OFF_POS_X + 4 || RR_OFF_POS_Z != RR_OFF_POS_X + 8 || \
    RR_OFF_INTERACT_POS_Y != RR_OFF_INTERACT_POS_X + 4 || \
    RR_OFF_INTERACT_POS_Z != RR_OFF_INTERACT_POS_X + 8
#error Position fields are no longer contiguous; update the position reader.
#endif

#define RUNTIME_FILE "robrun_runtime.txt"

/* Generic-wrapper offsets (measured, not in the metadata):
 *   PrimitiveData<T>.value +0x18, ReferenceData<T>.value +0x18,
 *   EnumItem.Name string +0x10. */
#define RR_OFF_PRIM_VALUE 0x18
#define RR_OFF_REF_VALUE  0x18
#define RR_OFF_DESC_NAME  0x10
#define TR_READ_LEN  (RR_OFF_CTM_ROLL + 4 - RR_OFF_CTM_X)   /* X..Roll = 24 B */
#define XF_THREADS 8
#define BATCH_MAX 64
static void xf_pool_init(void);
#define MAX_HITS 64
static uint32_t g_saved_pid = 0;
static uint64_t g_saved_world = 0;
static uint64_t g_k_world;
static uint64_t g_world;
static uint64_t g_battle = 0;
static uint64_t g_battle_model = 0;
static uint64_t g_views_updater = 0;
static volatile LONG64 g_time_model;
static volatile LONG64 g_time_world;
static volatile LONG g_tick_period;
/* Number of markers corrected by tick extrapolation in the last snapshot.
 * A successful mesh pose overrides extrapolation, so zero is valid when rigs
 * provide every displayed position.
 */
static volatile LONG g_ex_count;
static int g_pose_clock_changed;


static uint64_t g_aim_updater = 0;
static uint64_t g_silent_input,g_silent_input_owner;
static uint64_t g_mouse_sensitivity,g_mouse_sensitivity_owner;
#define MAX_CANDS 16
static uint64_t g_hits[MAX_HITS];
static volatile LONG g_nhits;
static uint64_t g_cands[MAX_CANDS];
static int g_ncands;
static void collect_hits(const char* name);
static void collect_candidates(const char* name);
static void find_heap_regions(void);
static uint64_t resolve_class(const char* name);
static uint64_t resolve_camera_class(const char* name);
static uint64_t resolve_world_class(void);
static int  g_batch_state = 0;   /* 0 unknown, 1 batch works, -1 unsupported */

#define SCAN_THREADS 8

static uint64_t g_name_lo = 0x13800000000ULL, g_name_hi = 0x13A00000000ULL;
static uint64_t g_inst_lo = 0x13A00000000ULL, g_inst_hi = 0x13E00000000ULL;

static uint64_t g_module = 0;
static uint64_t g_cam_obj = 0;
static uint64_t g_k_cam = 0;
static uint64_t g_k_char = 0;
static float    g_fov = 60.0f;
static DWORD    g_last_scan = 0;
static uint64_t g_anchor = 0;       /* first character of the last scan    */
static char     g_status[256] = "idle";

typedef struct { float p[4], q[4], s[4]; } MESH_TRS;
typedef struct {
    uint64_t obj, tr, skel;
    uint64_t dead_data,knock_phase_data,knock_end_data;
    uint64_t roster_slot;
    int64_t public_id;
    RR_V3 hidden_pos;
    RR_V3 hidden_anchor;
    int hidden_in_object;
    uint64_t mesh_h;
    int      mesh_idx[5];
    uint64_t mesh_native[5];
    int      mesh_first, mesh_span;
    int      cham_idx[RR_CHAM_BONES];
    uint64_t cham_native[RR_CHAM_BONES];
    int      cham_ready;
    DWORD    mesh_view_at;          /* last fully validated view mapping */
    int32_t  id;
    int      armor, crouch, local;
    int      inveh, vehicle_id;
    float    dist;
    char     role[20];
    char     clan_tag[64];
    char     weapon[20];
    char     veh[20];
    char     name[RR_NAME_MAX];
} ENT_CACHE;
static void cache_cham_rig(ENT_CACHE* e, const ENT_CACHE* previous);

/* Per-character pose cache and its last use time. */
typedef struct {
    uint64_t obj;
    uint64_t life_dead_ref,life_phase_ref,life_end_ref;
    DWORD life_at;
    int life_dead,life_downed;
    DWORD    t;
    int      ok;
    uint64_t cham_root;
    DWORD    cham_time;
    RR_V3    cham_origin;
    float    cham_skin[RR_CHAM_BONES][12];
    uint64_t mesh_h, mesh_head;
    DWORD    mesh_time;
    int      mesh_valid, mesh_cham_valid, mesh_cham_ready;
    int      mesh_nbones, mesh_full_rig, mesh_group[4];
    float    cham_yaw;
    unsigned cham_hold_since;
    int      cham_hold_pending;
    RR_V3    mesh_origin;
    float    mesh_bone[RR_MAX_BONES][3];
    RR_V3    mesh_feet, mesh_top;
    RR_POSE_GATE arm_gate[2];
    RR_POSE_GATE torso_gate;
    RR_POSE_GATE head_gate;
    MESH_TRS torso_trs[4];
    MESH_TRS head_trs[RR_RIG_L_ARM_0_JNT-RR_RIG_M_HEAD_1_JNT];
    MESH_TRS arm_trs[RR_RIG_R_ARMTWIST_JNT-RR_RIG_L_ARM_0_JNT+1];
} MOTION;
#define MOTION_SLOTS 96
static MOTION g_motion[MOTION_SLOTS];

static MOTION* motion_slot(uint64_t obj) {
    int free_i = -1;
    for (int i = 0; i < MOTION_SLOTS; i++) {
        if (g_motion[i].ok && g_motion[i].obj == obj) return &g_motion[i];
        if (!g_motion[i].ok && free_i < 0) free_i = i;
    }
    if (free_i < 0) {
        free_i = 0;
        for (int i = 1; i < MOTION_SLOTS; i++)
            if (g_motion[i].t < g_motion[free_i].t) free_i = i;
    }
    memset(&g_motion[free_i], 0, sizeof(MOTION));
    g_motion[free_i].obj = obj;
    return &g_motion[free_i];
}

static ENT_CACHE g_cache[RR_MAX_PLAYERS];   /* published snapshot            */
static ENT_CACHE g_stage[RR_MAX_PLAYERS];   /* scan target                   */
#define RR_MAX_VEHICLES 128
#define RR_VEHICLE_POSE_DEPTH 8
typedef struct {
    uint64_t obj, klass, tr, marker_transform, marker_native, marker_h;
    uint64_t render_trs[RR_VEHICLE_POSE_DEPTH];
    int render_depth;
    uint64_t render_transform, render_native, render_hierarchy;
    int render_index;
    DWORD render_view_at;
    int32_t id; int kind, occupants, occupants_known, marker_idx;
    char name[RR_NAME_MAX];
    char role[20];
} VEH_CACHE;
static VEH_CACHE g_vehicles[RR_MAX_VEHICLES], g_vehicles_stage[RR_MAX_VEHICLES];
static int g_nvehicles;
static uint64_t g_vehicle_world;
static unsigned g_vehicle_generation;
#define RR_MAX_LOOT 192
typedef struct {
    int32_t id;
    int kind, rarity;
    RR_V3 pos;
    char name[RR_NAME_MAX];
    /* Addresses retained from the validated loot chain for later write
     * requests. Zero means unavailable. Revalidate before each write because
     * an object can move or be recycled after the cache is published.
     */
    uint64_t obj;        /* LootNodeModel / RandomLootObjectModel            */
    uint64_t pos_addr;   /* the Vector3 position inside its description      */
    uint64_t flag_addr;  /* the BoolData payload: taken (kind 1) / empty (2) */
    /* Retain the resolved description objects for diagnostics so a dump uses
     * the same chain that produced the displayed entry.
     */
    uint64_t desc;       /* LocationLootNodeDescription / RandomLootObject.. */
    uint64_t loot;       /* LootNodeLootDescription / LootObjectItemDesc..   */
    uint64_t inv;        /* InventoryItemDescription                         */
    int type_key;
} LOOT_CACHE;
static LOOT_CACHE g_loot[2][RR_MAX_LOOT];
static int g_nloot[2];
static uint64_t g_loot_world[2];
static DWORD g_loot_stamp[2];
static RR_CARGO_BAG g_item_markers[2][128];
static int g_nitem_markers[2];
#define RR_MAX_WORLD_MARKERS 256
static LOOT_CACHE g_world_markers[RR_MAX_WORLD_MARKERS];
static int g_nworld_markers;
static uint64_t g_markers_world;
static DWORD g_markers_stamp;
static void cache_world_markers(void);
static RR_SECURITY_CAMERA g_security_cameras[RR_MAX_SECURITY_CAMERAS];
static int g_nsecurity_cameras;
static uint64_t g_security_world;
static uint32_t g_security_pid;
static DWORD g_security_stamp;
static void cache_security_cameras(void);
static RR_ALARM_BOX g_alarm_boxes[RR_MAX_ALARM_BOXES];
static int g_nalarm_boxes;
static uint64_t g_alarm_world;
static uint32_t g_alarm_pid;
static DWORD g_alarm_stamp;
static void cache_alarm_boxes(void);
static RR_CARGO_BAG g_cargo_bags[RR_MAX_CARGO_BAGS];
static int g_ncargo_bags;
static RR_CARGO_TYPE g_cargo_types[128];
static int g_ncargo_types;
static uint64_t g_cargo_world;
static uint32_t g_cargo_pid;
static DWORD g_cargo_stamp;
static void cache_cargo_bags(void);
static int read_camera(RR_CAMERA* cam);
static int       g_ncache = 0;
static int       g_stage_n = 0;
static CRITICAL_SECTION g_cache_cs;
static int       g_cs_ready = 0;
static volatile LONG g_worker_started = 0;
static volatile LONG g_refresh_requested;
static volatile LONG g_scene_generation;
static SRWLOCK g_scene_bind_lock=SRWLOCK_INIT;

typedef RR_HIDE_OBJECT HIDE_OBJECT;
static HIDE_OBJECT g_hide_objects[RR_MAX_HIDE_OBJECTS];
static RR_HIDE_SNAPSHOT g_hide_snapshot;
static int g_nhide_objects;
static uint64_t g_hide_world;
static DWORD g_hide_stamp;
static void cache_hide_objects(void);

/* Status. */

static void set_status(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_status, sizeof(g_status), fmt, ap);
    va_end(ap);
}

static volatile LONG g_camera_native_status,g_camera_cache_gap_max;
void game_status(char* out, size_t n) {
    if (!out || !n) return;
    LONG period = InterlockedCompareExchange(&g_tick_period, 0, 0);
    if (period > 0) snprintf(out, n, "%s tick=%ldms native_camera=%ld cache_gap_deg=%.1f", g_status, period,InterlockedCompareExchange(&g_camera_native_status,0,0),InterlockedCompareExchange(&g_camera_cache_gap_max,0,0)*.001);
    else snprintf(out, n, "%s timing=unavailable", g_status);
}
int  game_instance_mode(void) { return 1; }
uint64_t game_world_addr(void) { return g_world; }
int  game_prim_offset(void) { return 0; }
int  game_dict_offset(void) { return 0x10; }
uint64_t game_lens_debug(void) { return g_aim_updater; }

/* Runtime file. */

static void runtime_save(void) {
    /* Do not replace a usable runtime cache with a failed discovery result;
     * otherwise the next launch can inherit invalid anchors and narrowed ranges.
     */
    FILE* f;
    if (!PL(g_world) || !PL(g_k_world)) return;

    f = fopen(RUNTIME_FILE, "w");
    if (!f) return;
    fprintf(f, "# written by RobRun; delete to force a rescan\n");
    fprintf(f, "class_camera=0x%llX\n", (unsigned long long)g_k_cam);
    fprintf(f, "class_char=0x%llX\n", (unsigned long long)g_k_char);
    fprintf(f, "class_world=0x%llX\n", (unsigned long long)g_k_world);
    fprintf(f, "pid=%u\n", (unsigned)g_rr_pid);
    fprintf(f, "world=0x%llX\n", (unsigned long long)g_world);
    fprintf(f, "camera=0x%llX\n", (unsigned long long)g_cam_obj);
    fprintf(f, "fov_x100=%d\n", (int)(g_fov * 100.0f));
    fprintf(f, "scan_name_lo=0x%llX\n", (unsigned long long)g_name_lo);
    fprintf(f, "scan_name_hi=0x%llX\n", (unsigned long long)g_name_hi);
    fprintf(f, "scan_inst_lo=0x%llX\n", (unsigned long long)g_inst_lo);
    fprintf(f, "scan_inst_hi=0x%llX\n", (unsigned long long)g_inst_hi);
    fclose(f);
}

static void runtime_load(void) {
    FILE* f = fopen(RUNTIME_FILE, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!line[0] || line[0] == '#') continue;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char* k = line;
        const char* v = eq + 1;
        if (!strcmp(k, "class_camera")) g_k_cam = strtoull(v, NULL, 0);
        else if (!strcmp(k, "class_char")) g_k_char = strtoull(v, NULL, 0);
        else if (!strcmp(k, "class_world")) g_k_world = strtoull(v, NULL, 0);
        else if (!strcmp(k, "pid")) g_saved_pid = (uint32_t)strtoul(v, NULL, 0);
        else if (!strcmp(k, "world")) g_saved_world = strtoull(v, NULL, 0);
        else if (!strcmp(k, "camera")) g_cam_obj = strtoull(v, NULL, 0);
        else if (!strcmp(k, "fov_x100")) { int _i = atoi(v); g_fov = (float)_i / 100.0f; }
        else if (!strcmp(k, "scan_name_lo")) g_name_lo = strtoull(v, NULL, 0);
        else if (!strcmp(k, "scan_name_hi")) g_name_hi = strtoull(v, NULL, 0);
        else if (!strcmp(k, "scan_inst_lo")) g_inst_lo = strtoull(v, NULL, 0);
        else if (!strcmp(k, "scan_inst_hi")) g_inst_hi = strtoull(v, NULL, 0);
    }
    fclose(f);
    if (g_fov < 20.0f || g_fov > 140.0f) g_fov = 60.0f;

    /* If the cached scan found no world, keep candidate classes but discard
     * the failed address-range narrowing so the next scan can search broadly.
     */
    if (!PL(g_k_world) && !PL(g_saved_world)) {
        g_k_world = 0;
        g_saved_world = 0;
        g_saved_pid = 0;
        g_name_lo = g_name_hi = 0;
        g_inst_lo = g_inst_hi = 0;
    }
}

/* Validation. */

static int class_named(uint64_t k, const char* want) {
    if (!PL(k)) return 0;
    char nm[128];
    if (!u_class_name(k, nm, sizeof(nm))) return 0;
    return !_stricmp(nm, want);
}

static int camera_validate(uint64_t c) {
    if (!PL(c) || !class_named(u_klass(c), "BattleCameraModel")) return 0;
    RR_V3 fwd, pos;
    if (!rr_read(c + RR_OFF_CAM_FWD, &fwd, sizeof(fwd))) return 0;
    if (!rr_read(c + RR_OFF_CAM_POS, &pos, sizeof(pos))) return 0;
    float len = sqrtf(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
    if (!(len > 0.9f && len < 1.1f)) return 0;
    if (!isfinite(pos.x) || !isfinite(pos.y) || !isfinite(pos.z)) return 0;
    return 1;
}

/* 1 = plausible, 0 = stale/invalid, -1 = local player unavailable. */
static int camera_near_local(uint64_t c) {
    if (!camera_validate(c)) return 0;
    if(c==g_cam_obj&&br_get()->freecam&&br_get()->telem_freecam_state==1)return 1;
    uint64_t local_tr = 0;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    for (int i = 0; i < g_ncache; ++i) {
        if (g_cache[i].local) { local_tr = g_cache[i].tr; break; }
    }
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    float lp[3], cp[3];
    if (!PL(local_tr) || !rr_read(local_tr + RR_OFF_CTM_X, lp, sizeof(lp))) return -1;
    if (!rr_read(c + RR_OFF_CAM_POS, cp, sizeof(cp))) return 0;
    float x = cp[0]-lp[0], y = cp[1]-lp[1], z = cp[2]-lp[2];
    return x*x + y*y + z*z < 30.0f*30.0f;
}

/* Class discovery. */

static int ascii_at(uint64_t ptr, char* out, size_t n) {
    out[0] = 0;
    if (!PL(ptr)) return 0;
    static const size_t tries[] = { 96, 64, 32, 16, 8 };
    char tmp[96];
    int ok = 0;
    for (size_t t = 0; t < sizeof(tries) / sizeof(tries[0]); t++)
        if (rr_read(ptr, tmp, tries[t])) { ok = 1; break; }
    if (!ok) return 0;
    size_t i = 0;
    while (i + 1 < sizeof(tmp) && i + 1 < n && tmp[i]) {
        unsigned char c = (unsigned char)tmp[i];
        if (c < 32 || c > 126) return 0;
        out[i++] = tmp[i];
    }
    out[i] = 0;
    return i > 0;
}

/* UnityPlayer's GOM and native component layout are build-specific. Treat the
 * dump as a hint: bound every walk and verify all managed types and links. */
#define RR_UNITY_GOM_RVA 0x2230768u
typedef struct { uint64_t world, battle, camera, battle_model, aim, input, updater, views, sensitivity; } ENTRY_ROOTS;
static int views_updater_valid(uint64_t updater,uint64_t battle);
static uint64_t g_entry_object;
static uint32_t g_entry_pid;
static DWORD g_entry_scan_at;

int game_network_status(RR_NETWORK_STATUS* out){
    if(!out)return 0;memset(out,0,sizeof(*out));
    uint32_t pid=g_rr_pid;uint64_t entry=g_entry_object,game,model,owner,network=0;
    if(!pid||g_entry_pid!=pid||!u_is(entry,"UnityEntry")||
       !rr_read(entry+RR_OFF_ENTRY_GAME,&game,8)||!u_is(game,"Game")||
       !rr_read(game+RR_OFF_GAME_MODEL,&model,8)||!u_is(model,"GameModel")||
       !rr_read(model+RR_OFF_GAME_BATTLE,&owner,8))return 0;
    RR_NETWORK_STATUS next={0};next.state=RR_NETWORK_IDLE;
    if(owner){
        if(!u_is(owner,"BattleModel")||!rr_read(owner+RR_OFF_BATTLE_NETWORK,&network,8)||
           !u_is(network,"NetworkConnectionStatusModel"))return 0;
        unsigned char payload[RR_OFF_NETWORK_CONNECTED-RR_OFF_NETWORK_PACKET+1];
        if(!rr_read(network+RR_OFF_NETWORK_PACKET,payload,sizeof(payload)))return 0;
        memcpy(&next.lost_packet,payload,4);
        memcpy(&next.lost_input,payload+RR_OFF_NETWORK_INPUT-RR_OFF_NETWORK_PACKET,4);
        memcpy(&next.ping_ms,payload+RR_OFF_NETWORK_PING-RR_OFF_NETWORK_PACKET,8);
        next.has_connection=payload[RR_OFF_NETWORK_CONNECTED-RR_OFF_NETWORK_PACKET];
        if(next.has_connection>1)return 0;
        if(next.has_connection){
            if(!isfinite(next.lost_packet)||next.lost_packet<0||next.lost_packet>1||
               !isfinite(next.lost_input)||next.lost_input<0||next.lost_input>1||next.ping_ms<0)return 0;
        }else{next.lost_packet=next.lost_input=0;next.ping_ms=0;}
        next.state=RR_NETWORK_SESSION;
    }
    /* Never publish a previous BattleModel if the chain changed mid-read. */
    uint64_t current;
    if(pid!=g_rr_pid||g_entry_pid!=pid||entry!=g_entry_object||
       !rr_read(entry+RR_OFF_ENTRY_GAME,&current,8)||current!=game||
       !rr_read(game+RR_OFF_GAME_MODEL,&current,8)||current!=model||
       !rr_read(model+RR_OFF_GAME_BATTLE,&current,8)||current!=owner||
       (owner&&(!rr_read(owner+RR_OFF_BATTLE_NETWORK,&current,8)||current!=network)))return 0;
    *out=next;return 1;
}

static uint64_t entry_component(uint64_t object) {
    uint64_t array = rr_u64(object + 0x20);
    int count = rr_i32(object + 0x30);
    if (!PL(array) || count < 1 || count > 256) return 0;
    for (int i = 0; i < count; ++i) {
        uint64_t native = rr_u64(array + (uint64_t)i * 0x10 + 8);
        if (!PL(native)) continue;
        uint64_t handle = rr_u64(native + 0x18) & ~7ULL;
        uint64_t managed = PL(handle) ? rr_u64(handle) : 0;
        if (u_is(managed, "UnityEntry")) return managed;
        managed = rr_u64(native + 0x28);
        if (u_is(managed, "UnityEntry")) return managed;
    }
    return 0;
}

/* UnityEntry survives ordinary server changes. Reuse its managed component,
 * but follow and validate its current Game/scene links on every probe. */
static int entry_from_managed(uint64_t entry,ENTRY_ROOTS* roots){
    if(!u_is(entry,"UnityEntry"))return 0;
    uint64_t game=rr_u64(entry+RR_OFF_ENTRY_GAME);
    uint64_t model=u_is(game,"Game")?rr_u64(game+RR_OFF_GAME_MODEL):0;
    uint64_t owner=u_is(model,"GameModel")?rr_u64(model+RR_OFF_GAME_BATTLE):0;
    if(!u_is(owner,"BattleModel"))return 0;
    uint64_t battle=rr_u64(owner+RR_OFF_BATTLE_ENTITIES);
    uint64_t world=u_is(battle,"BattleEntitiesModel")?rr_u64(battle+RR_OFF_BATTLE_WORLD):0;
    if(!u_is(world,"WorldEntitiesModel"))return 0;
    ENTRY_ROOTS found={0};found.world=world;found.battle=battle;found.battle_model=owner;
    uint64_t global=rr_u64(model+RR_OFF_AIM_GAME_GLOBAL);
    uint64_t sensitivity=u_is(global,"GlobalModel")?rr_u64(global+RR_OFF_AIM_GLOBAL_SENSITIVITY):0;
    if(u_is(sensitivity,"SensitivityModel"))found.sensitivity=sensitivity;
    uint64_t processor=rr_u64(game+RR_OFF_GAME_START_PROCESSOR);
    uint64_t manager=u_is(processor,"StartGameProcessor")&&rr_u64(processor+0x10)==model?rr_u64(processor+0x20):0;
    uint64_t screen=u_is(manager,"ScreenManager")&&rr_u64(manager+0x18)==model?rr_u64(manager+0x50):0;
    uint64_t updater=u_is(screen,"BattleScreenUpdater")?rr_u64(screen+0x18):0;
    if(u_is(updater,"BattleUpdater")&&rr_u64(updater+RR_OFF_FC_OWNER_MODEL)==owner)found.updater=updater;
    uint64_t views=found.updater?rr_u64(updater+RR_OFF_OWNER_VIEWS):0;
    if(views_updater_valid(views,battle))found.views=views;
    uint64_t aim=found.updater?rr_u64(updater+RR_OFF_FC_OWNER_AIM):0;
    if(u_is(aim,"BattleAimTargetUpdater")&&rr_u64(aim+RR_OFF_AIM_BATTLE)==battle&&
       u_is(rr_u64(aim+RR_OFF_AIM_BRAIN),"CinemachineBrain"))found.aim=aim;
    uint64_t input=found.updater?rr_u64(updater+0x38):0;
    if(u_is(input,"BattleInputDataModel"))found.input=input;
    uint64_t camera=rr_u64(owner+RR_OFF_BATTLE_CAMERA);
    if(camera_validate(camera))found.camera=camera;
    if(rr_u64(model+RR_OFF_GAME_BATTLE)!=owner||rr_u64(battle+RR_OFF_BATTLE_WORLD)!=world)return 0;
    *roots=found;return 1;
}

static int entry_roots(ENTRY_ROOTS* roots) {
    uint64_t module = 0; uint32_t size = 0;
    memset(roots, 0, sizeof(*roots));
    if(g_entry_pid==g_rr_pid&&entry_from_managed(g_entry_object,roots))return 1;
    if(g_entry_pid==g_rr_pid&&u_is(g_entry_object,"UnityEntry")&&GetTickCount()-g_entry_scan_at<5000)return 0;
    g_entry_scan_at=GetTickCount();
    if (!rr_module("UnityPlayer.dll", &module, &size) ||
        size < RR_UNITY_GOM_RVA + 8) return 0;
    uint64_t gom = rr_u64(module + RR_UNITY_GOM_RVA);
    if (!PL(gom)) return 0;
    const unsigned lists[] = { 0x18, 0x28, 0x08 };
    for (unsigned l = 0; l < sizeof(lists)/sizeof(lists[0]); ++l) {
        uint64_t node = rr_u64(gom + lists[l]);
        uint64_t end = rr_u64(gom + lists[l] - 8);
        for (int n = 0; PL(node) && node != end && n < 4096; ++n) {
            uint64_t object = rr_u64(node + 0x10);
            char name[64];
            if (PL(object) && ascii_at(rr_u64(object + 0x50), name, sizeof(name)) &&
                !strcmp(name, "UnityEntry")) {
                uint64_t entry = entry_component(object);
                if(u_is(entry,"UnityEntry")){g_entry_object=entry;g_entry_pid=g_rr_pid;}
                if(entry_from_managed(entry,roots)){
                    g_entry_object=entry;g_entry_pid=g_rr_pid;return 1;
                }
            }
            uint64_t next = rr_u64(node + 8);
            if (next == node) break;
            node = next;
        }
    }
    return 0;
}

int game_instant_loot_tick(int enabled){
    static RR_IL_STATE state;
    if(!enabled){memset(&state,0,sizeof(state));return 0;}
    ENTRY_ROOTS roots;
    if(!entry_roots(&roots)||roots.world!=g_world||roots.battle!=g_battle){memset(&state,0,sizeof(state));return 0;}
    uint64_t game=rr_u64(g_entry_object+RR_OFF_ENTRY_GAME),model=rr_u64(game+RR_OFF_GAME_MODEL);
    uint64_t global=u_is(model,"GameModel")?rr_u64(model+RR_OFF_AIM_GAME_GLOBAL):0;
    return rr_il_tick(&state,game,global,g_module,g_rr_pid,enabled);
}

int game_entry_probe(uint64_t* world, uint64_t* battle, uint64_t* camera) {
    ENTRY_ROOTS roots;
    int ok = entry_roots(&roots);
    if (world) *world = roots.world;
    if (battle) *battle = roots.battle;
    if (camera) *camera = roots.camera;
    return ok;
}

int game_material_scene(RR_MATERIAL_SCENE* out){
    if(!out)return 0;memset(out,0,sizeof(*out));ENTRY_ROOTS roots={0};
    if(!entry_roots(&roots)||!roots.updater||roots.world!=g_world||roots.battle!=g_battle)return 0;
    *out=(RR_MATERIAL_SCENE){g_rr_pid,(uint32_t)g_scene_generation,roots.updater,g_battle+RR_OFF_BATTLE_WORLD,g_world};return 1;
}
static uint64_t material_view(uint64_t dictionary,int id,const char* type){
    uint64_t rows=0;int count=0,stride=0;
    if(!u_dict(dictionary,&count,&rows,&stride)||count<0||count>100000||stride!=24)return 0;
    uint64_t buckets=rr_u64(dictionary+U_DICT_BUCKETS),bucket_count=rr_u64(buckets+0x18);
    if(bucket_count&&bucket_count<=262144){
        int index=rr_i32(buckets+0x20+((uint32_t)id%bucket_count)*4)-1;
        for(int hop=0;hop<64&&index>=0&&index<count;++hop){unsigned char row[24];int next,key;uint64_t view;
            if(!rr_read(rows+(uint64_t)index*24,row,sizeof(row)))break;
            memcpy(&next,row+4,4);memcpy(&key,row+8,4);memcpy(&view,row+16,8);
            if(next<-1)break;if(key==id)return u_is(view,type)?view:0;
            if(next==index)break;index=next;
        }
    }
    if(count>4096)return 0;
    /* Read dictionary entries in bounded chunks rather than several IOCTLs
       per entry, per player. Unity can replace the dictionary between ticks. */
    unsigned char block[24*64];
    for(int at=0;at<count;at+=64){int n=count-at<64?count-at:64;
        if(!rr_read(rows+(uint64_t)at*24,block,(size_t)n*24))return 0;
        for(int i=0;i<n;++i){int32_t hash,key;uint64_t view;
            memcpy(&hash,block+i*24+4,4);memcpy(&key,block+i*24+8,4);
            if(hash<-1||key!=id)continue;
            memcpy(&view,block+i*24+16,8);return u_is(view,type)?view:0;
        }
    }return 0;
}
static void material_add(RR_MATERIAL_TARGET* out,int* count,int capacity,uint64_t renderer,unsigned palette){
    for(int i=0;i<*count;++i)if(out[i].renderer==renderer)return;
    if(*count>=capacity)return;
    static uint32_t renderer_pid;static uint64_t renderer_classes[2];
    if(renderer_pid!=g_rr_pid){memset(renderer_classes,0,sizeof(renderer_classes));renderer_pid=g_rr_pid;}
    uint64_t klass=u_klass(renderer);if(!PL(klass))return;
    if(klass!=renderer_classes[0]&&klass!=renderer_classes[1]){char name[64]={0};
        if(!u_class_name(klass,name,sizeof(name)))return;
        if(!strcmp(name,"SkinnedMeshRenderer"))renderer_classes[0]=klass;
        else if(!strcmp(name,"MeshRenderer"))renderer_classes[1]=klass;else return;
    }
    uint64_t native=rr_u64(renderer+0x10);if(!PL(native))return;
    const unsigned char* rgb=br_get()->color[palette].rgb;
    out[(*count)++]=(RR_MATERIAL_TARGET){renderer,native,klass,(uint32_t)rgb[0]|((uint32_t)rgb[1]<<8)|((uint32_t)rgb[2]<<16),palette};
}
static void material_array(RR_MATERIAL_TARGET* out,int* count,int capacity,uint64_t array,unsigned palette){
    if(!rr_user_range(array,0x20))return;
    uint64_t length=rr_u64(array+0x18);if(length>256)return;
    uint64_t objects[256];if(length&&!rr_read(array+0x20,objects,(size_t)length*8))return;
    for(unsigned i=0;i<length;++i)material_add(out,count,capacity,objects[i],palette);
}
static void material_customization(RR_MATERIAL_TARGET* out,int* count,int capacity,uint64_t view,unsigned palette){
    if(!u_is(view,"CharacterCustomizationView"))return;
    uint64_t array=rr_u64(view+0x20),length=rr_u64(array+0x18);if(length>8)return;
    static const unsigned slots[]={0x10,0x20,0x28,0x30,0x38,0x40,0x50,0x58,0x68,0x70,0x80,0x88,0x90,0xA0};
    for(unsigned i=0;i<length;++i){uint64_t lod=rr_u64(array+0x20+i*8),fields[23];
        if(!u_is(lod,"LodCharacterView")||!rr_read(lod+0x10,fields,sizeof(fields)))continue;
        for(unsigned j=0;j<sizeof(slots)/sizeof(slots[0]);++j)material_add(out,count,capacity,fields[(slots[j]-0x10)/8],palette);
        for(unsigned j=0xB0;j<=0xC0;j+=8)material_array(out,count,capacity,fields[(j-0x10)/8],palette);
    }
}
static void material_list(RR_MATERIAL_TARGET* out,int* count,int capacity,uint64_t list,unsigned palette){
    if(!u_is(list,"List`1"))return;
    uint64_t array=rr_u64(list+0x10);int size=rr_i32(list+0x18);
    if(size<0||size>256||rr_u64(array+0x18)<(unsigned)size)return;
    for(int i=0;i<size;++i)material_add(out,count,capacity,rr_u64(array+0x20+i*8),palette);
}
static int g_material_candidates,g_material_resolved;
typedef struct {int id,local,vehicle,relationships,palette,resolved,added,inveh,distance_hide;float dist;char role[24];} MATERIAL_DIAG;
static MATERIAL_DIAG g_material_diag[48];
static int g_material_diag_count;
int game_material_diag_text(char* out,size_t size){
    size_t at=0;if(!out||!size)return 0;out[0]=0;
    for(int i=0;i<g_material_diag_count&&at+160<size;++i){const MATERIAL_DIAG* d=&g_material_diag[i];
        at+=(size_t)snprintf(out+at,size-at,"  target id=%d local=%d vehicle=%d rel=%X role=%s dist=%.1f palette=%d resolved=%d added=%d inveh=%d distance_hide=%d\n",d->id,d->local,d->vehicle,d->relationships,d->role,d->dist,d->palette,d->resolved,d->added,d->inveh,d->distance_hide);}
    return (int)at;
}
int game_material_candidate_count(void){return g_material_candidates;}
int game_material_resolved_count(void){return g_material_resolved;}
int game_material_targets(RR_MATERIAL_TARGET* out,int capacity,const RR_PLAYER* players,int count){
    if(!out||capacity<1||!players||count<0||count>RR_MAX_PLAYERS)return -1;
    BR_Config* c=br_get();uint64_t world=g_world,owner=g_views_updater;
    if(!views_updater_valid(owner,g_battle))return -1;
    int found=0;g_material_candidates=0;g_material_resolved=0;g_material_diag_count=0;
    for(int i=0;i<count&&found<capacity;++i){const RR_PLAYER* p=&players[i];
        if(!p->valid||p->is_loot||!isfinite(p->dist)||(c->max_distance>0&&p->dist>c->max_distance*.01f))continue;
        if(p->is_vehicle){
            if(!c->vehicle_chams)continue;
            ++g_material_candidates;
            int helicopter=p->is_vehicle==2;unsigned palette=helicopter?4:3;
            uint64_t view=material_view(rr_u64(owner+(helicopter?RR_MAT_OFF_HELI_VIEWS:RR_MAT_OFF_CAR_VIEWS)),p->id,helicopter?"HelicopterEntityView":"CarEntityView");
            uint64_t material=view?rr_u64(view+(helicopter?RR_MAT_OFF_HELI_MATERIAL_VIEW:RR_MAT_OFF_CAR_MATERIAL_VIEW)):0;
            int before_found=found,resolved_vehicle=0;
            if(helicopter){if(u_is(material,"HelicopterMaterialView")){++g_material_resolved;resolved_vehicle=1;material_list(out,&found,capacity,rr_u64(material+RR_MAT_OFF_HELI_RENDERERS_LIST),palette);}}
            else if(u_is(material,"CarMaterialView")){
                ++g_material_resolved;resolved_vehicle=1;
                uint64_t groups=rr_u64(material+RR_MAT_OFF_CAR_GROUPS),array=rr_u64(groups+0x10);int size=rr_i32(groups+0x18);
                if(u_is(groups,"List`1")&&size>=0&&size<=64&&rr_u64(array+0x18)>=(unsigned)size)
                    for(int j=0;j<size;++j){uint64_t group=rr_u64(array+0x20+j*8);if(u_is(group,"RendererGroup"))material_list(out,&found,capacity,rr_u64(group+RR_MAT_OFF_CAR_SOLID_LIST),palette);}
            }
            if(g_material_diag_count<48){MATERIAL_DIAG* d=&g_material_diag[g_material_diag_count++];memset(d,0,sizeof(*d));d->id=p->id;d->vehicle=p->is_vehicle;d->dist=p->dist;d->palette=(int)palette;d->resolved=resolved_vehicle;d->added=found-before_found;}
            continue;
        }
        if(!c->cham_on||!c->cham_players)continue;
        ++g_material_candidates;
        unsigned palette=0;
        if(p->relationships&RR_REL_PARTY)palette=BR_COLOR_PARTY;
        else if(p->relationships&RR_REL_CLAN)palette=BR_COLOR_CLAN;
        else if(p->relationships&RR_REL_POLICE)palette=BR_COLOR_COWORKER;
        else if(p->dead)palette=5;
        else if(strstr(p->role,"cop"))palette=BR_COLOR_COP;
        else if(strstr(p->role,"robber"))palette=BR_COLOR_ROBBER;
        else if(strstr(p->role,"hubber")||strstr(p->role,"civilian"))palette=BR_COLOR_CIVILIAN;
        else if(strstr(p->role,"citizen"))palette=BR_COLOR_CITIZEN;
        if(c->visibility_colors&&p->visibility==RR_VIS_OCCLUDED)palette=(unsigned)br_color_hidden_index((int)palette);
        uint64_t view=material_view(rr_u64(owner+RR_OFF_VIEWS_CHARACTERS),p->id,"BattleCharacterEntityView");
        uint64_t visible=view?rr_u64(view+RR_MAT_OFF_CHAR_VIEW_RENDERERS):0,array=u_is(visible,"RendersVisibleView")?rr_u64(visible+RR_MAT_OFF_RENDERERS_ARRAY):0;
        MATERIAL_DIAG* diag=g_material_diag_count<48?&g_material_diag[g_material_diag_count++]:NULL;
        if(diag){memset(diag,0,sizeof(*diag));diag->id=p->id;diag->local=p->local;diag->relationships=(int)p->relationships;diag->dist=p->dist;diag->palette=(int)palette;strncpy(diag->role,p->role,sizeof(diag->role)-1);}
        if(!view)continue;++g_material_resolved;if(diag)diag->resolved=1;
        int before_found=found;
        material_array(out,&found,capacity,array,palette);
        /* Customization owns all LODs, including renderers missing from the
           serialized visibility list after a pooled outfit/view replacement. */
        material_customization(out,&found,capacity,rr_u64(view+0xB8),palette);
        uint64_t entity=material_view(rr_u64(g_battle+0x50),p->id,"BattleCharacterEntityModel");
        uint64_t client=entity?rr_u64(entity+0x20):0,visibility=u_is(client,"BattleCharacterClientModel")?rr_u64(client+0x98):0;
        if(!u_is(visibility,"BattleCharacterVisibleModel"))visibility=0;
        if(diag){diag->inveh=p->inveh;diag->distance_hide=visibility?rr_i32(visibility+0x10):-1;}
        uint64_t exclude=visible?rr_u64(visible+0x28):0,exclude_count=exclude?rr_u64(exclude+0x18):0;if(exclude_count>256)exclude_count=0;
        uint64_t excluded[256]={0};if(exclude_count&&!rr_read(exclude+0x20,excluded,(size_t)exclude_count*8))exclude_count=0;
        for(int j=before_found;j<found;++j){RR_MATERIAL_TARGET* t=out+j;t->visibility_model=visibility;
            t->flags=(visibility&&!p->hidden_in_object?1u:0u)|(p->dead?2u:0u);
            for(unsigned k=0;k<exclude_count;++k)if(excluded[k]==t->renderer){t->flags&=~1u;break;}
        }
        if(diag)diag->added=found-before_found;
    }
    return world==g_world&&owner==g_views_updater?found:-1;
}

static int class_plausible(uint64_t k, const char* want) {
    /* Do not require an image or namespace string: valid global-namespace
     * classes may lack them. Check the class name here and validate discovered
     * instances separately.
     */
    if (!PL(k)) return 0;
    return class_named(k, want);
}

static int find_names(const char* name, uint64_t* out, int max) {
    size_t len = strlen(name);
    uint8_t pat[128];
    if (len + 2 > sizeof(pat) || max <= 0) return 0;
    pat[0] = 0;
    memcpy(pat + 1, name, len);
    pat[len + 1] = 0;
    size_t plen = len + 2;

    static uint8_t buf[0x10000];
    static uint8_t win[0x10000 + 128];
    size_t winlen = 0;
    int found = 0;
    for (uint64_t a = g_name_lo; a < g_name_hi; a += sizeof(buf)) {
        size_t n = (size_t)((g_name_hi - a) < sizeof(buf) ? (g_name_hi - a) : sizeof(buf));
        if (!rr_read(a, buf, n)) { winlen = 0; continue; }
        memcpy(win + winlen, buf, n);
        size_t total = winlen + n;
        uint64_t base = a - (uint64_t)winlen;
        for (size_t i = 0; i + plen <= total && found < max; i++)
            if (memcmp(win + i, pat, plen) == 0)
                out[found++] = base + i + 1;
        size_t k = (total < plen - 1) ? total : plen - 1;
        memmove(win, win + total - k, k);
        winlen = k;
    }
    return found;
}

static uint64_t find_class(const char* name) {
    uint64_t names[8];
    int n = find_names(name, names, 8);
    if (!n) return 0;
    static uint8_t buf[0x10000];
    for (int c = 0; c < n; c++) {
        uint64_t nameptr = names[c];
        for (uint64_t a = g_name_lo; a < g_name_hi; a += sizeof(buf)) {
            size_t sz = (size_t)((g_name_hi - a) < sizeof(buf) ? (g_name_hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != nameptr) continue;
                uint64_t k = a + i - 0x10;
                if (class_plausible(k, name)) return k;
            }
        }
    }
    return 0;
}

/* Character scan. */

/* Resolve only a live, explicitly referenced hiding object in this world.
 * Managed field offsets are generated from the supplied CppSDK; replication of this
 * state for other players still needs live verification. */
static int hidden_object_find(uint64_t character, HIDE_OBJECT* out) {
    uint64_t world = g_world;
    if (!PL(world) || rr_u64(world) != g_k_world) return 0;
    uint64_t state = rr_u64(character + RR_OFF_CHAR_STATE);
    if (!u_is(state, "BattleCharacterStateModel")) return 0;
    uint64_t hidden = rr_u64(state + RR_OFF_STATE_HIDDEN);
    if (!u_is(hidden, "CharacterHideObjectStateModel")) return 0;
    uint64_t data = rr_u64(hidden + RR_OFF_HIDDEN_ID_DATA);
    if (!u_is(data, "BattleEntityIdData") && !u_is(data, "IntData")) return 0;
    int32_t id = -1;
    if (!rr_read(data + RR_OFF_PRIM_VALUE, &id, sizeof(id)) || id < 0) return 0;
    uint64_t dict = rr_u64(world + RR_OFF_WEM_HIDE_OBJECTS), entries = 0;
    int n = 0, stride = 0;
    if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18) return 0;
    for (int i = 0; i < n; ++i) {
        uint8_t entry[0x18]; int32_t key,hash; uint64_t obj;
        if (!rr_read(entries + (uint64_t)i * 0x18, entry, sizeof(entry))) return 0;
        memcpy(&key, entry + 8, sizeof(key));
        memcpy(&hash,entry,4);if(hash<0)continue;
        memcpy(&obj, entry + 0x10, sizeof(obj));
        if (key != id || !u_is(obj, "HideObjectModel")) continue;
        return rr_hide_object_read(obj,id,out)&&world==g_world&&rr_u64(world)==g_k_world;
    }
    return 0;
}
static int hidden_object_position(uint64_t character,RR_V3* out) {
    HIDE_OBJECT object;if(!hidden_object_find(character,&object))return 0;
    *out=object.pos;return 1;
}

static void read_character_life(const ENT_CACHE* entry,int* dead,int* downed){
    unsigned char is_dead=2;uint64_t phase=UINT64_MAX;int64_t end=INT64_MAX;
    RR_RD_REQ requests[3];int n=0;
    if(PL(entry->dead_data))requests[n++]=(RR_RD_REQ){entry->dead_data+RR_OFF_PRIM_VALUE,1,&is_dead};
    if(PL(entry->knock_phase_data))requests[n++]=(RR_RD_REQ){entry->knock_phase_data+RR_OFF_REF_VALUE,8,&phase};
    if(PL(entry->knock_end_data))requests[n++]=(RR_RD_REQ){entry->knock_end_data+RR_OFF_PRIM_VALUE,8,&end};
    if(n&&rr_read_batch(requests,n)<0)for(int i=0;i<n;++i)rr_read(requests[i].addr,requests[i].dst,requests[i].size);
    *dead=is_dead==1;*downed=-1;
    /* RIP-relative class reference used by the game's IsKnockedOut getter. */
    uint64_t replication=rr_u64(g_module+RR_NATIVE_REPLICATION_CLASS);int64_t minimum=0;char class_name[64];
    if(!u_class_name(replication,class_name,sizeof(class_name))||strcmp(class_name,"ReplicationUtil")||
       !rr_read(rr_u64(replication+U_CLASS_STATIC),&minimum,8))return;
    if(end==INT64_MAX)return;
    if(end==minimum){*downed=0;return;}
    if(!phase){*downed=0;return;}
    if(!PL(phase)||!u_is(phase,"KnockoutPhaseDescription"))return;
    uint64_t statics=rr_u64(u_klass(phase)+U_CLASS_STATIC);
    uint64_t knocked=PL(statics)?rr_u64(statics+RR_OFF_KNOCKED_STATIC):0;
    uint64_t revived=PL(statics)?rr_u64(statics+RR_OFF_REVIVED_STATIC):0;
    *downed=rr_life_downed(1,end,minimum,phase,knocked,revived);
}
static void cache_common_life(ENT_CACHE* c,uint64_t common){
    if(u_is(common,"BattleCharacterCommonData")){
        uint64_t life=rr_u64(common+RR_OFF_COMMON_IS_DEAD);
        uint64_t phase=rr_u64(common+RR_OFF_COMMON_KNOCKOUT_PHASE);
        uint64_t end=rr_u64(common+0x158);
        if(u_is(life,"BoolData"))c->dead_data=life;
        if(u_is(phase,"ReferenceData`1"))c->knock_phase_data=phase;
        if(u_is(end,"TimestampData"))c->knock_end_data=end;
    }
}

static void fill_entry(ENT_CACHE* c, uint64_t p) {
    memset(c, 0, sizeof(*c));
    c->obj = p;
    c->armor = -1;
    c->crouch = -1;
    c->vehicle_id = -1;
    c->local = PL(rr_u64(p + RR_OFF_CHAR_PBM));

    uint8_t head[0x60];
    if (!rr_read(p, head, sizeof(head))) { c->obj = 0; return; }
    /* Recheck the class pointer before using a cached object. Freed objects
     * can retain readable bytes until the allocator reuses their storage.
     */
    {
        uint64_t klass = 0;
        memcpy(&klass, head, 8);
        if (klass != g_k_char) { c->obj = 0; return; }
    }
    memcpy(&c->id, head + RR_OFF_CHAR_ID, 4);
    memcpy(&c->tr, head + RR_OFF_CHAR_TRANSFORM, 8);
    /* SkeletonModel is at +0x138, outside the 0x60-byte header read. */
    c->skel = rr_u64(p + RR_OFF_CHAR_SKELETON);
    if (!c->local || br_get()->show_self) {
        HIDE_OBJECT hidden;
        if(hidden_object_find(p,&hidden)) {
            c->hidden_in_object=1;c->hidden_pos=hidden.pos;c->hidden_anchor=hidden.anchor;
        }
    }
    if (!PL(c->tr) && !c->hidden_in_object) { c->obj = 0; return; }

    uint64_t dead_model=rr_u64(p+RR_OFF_CHAR_ISDEAD);
    if(u_is(dead_model,"PrimitiveModel`1")){
        uint64_t value=rr_u64(dead_model+0x10);
        if(u_is(value,"BoolData"))c->dead_data=value;
    }
    uint64_t knockout=rr_u64(p+RR_OFF_CHAR_KNOCKOUT);
    if(u_is(knockout,"KnockoutModel")){
        uint64_t phase=rr_u64(knockout+RR_OFF_KNOCKOUT_PHASE_DATA);
        uint64_t end=rr_u64(knockout+0x10);
        if(u_is(phase,"ReferenceData`1"))c->knock_phase_data=phase;
        if(u_is(end,"TimestampData"))c->knock_end_data=end;
    }

    uint64_t data = rr_u64(p + RR_OFF_CHAR_DATA);
    if (PL(data)) {
        uint64_t common = rr_u64(data + RR_OFF_DATA_COMMON);
        uint64_t pub = rr_u64(data + RR_OFF_DATA_PUBLIC);
        if (PL(common)) {
            /* Read the replicated fields directly when the model wrappers
               were unavailable during roster discovery. */
            cache_common_life(c,common);
            uint64_t ref = rr_u64(common + RR_OFF_COMMON_ROLE);
            uint64_t desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
            uint64_t str = PL(desc) ? rr_u64(desc + RR_OFF_DESC_NAME) : 0;
            if (PL(str)) u_string(str, c->role, sizeof(c->role));
            c->role[sizeof(c->role) - 1] = 0;
            /* Require a replicated role to reject templates and unspawned objects
             * that would otherwise appear as stationary markers.
             */
            if (!c->role[0]) { c->obj = 0; return; }
            /* The item in hands is replicated for remote characters. */
            ref = rr_u64(common + RR_OFF_COMMON_ITEM_IN_HANDS);
            desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
            str = PL(desc) ? rr_u64(desc + RR_OFF_DESC_NAME) : 0;
            if (PL(str)) u_string(str, c->weapon, sizeof(c->weapon));
        }
        if (PL(pub)) {
            uint64_t bd = rr_u64(pub + RR_OFF_PUBLIC_ARMOR);
            if (PL(bd)) { uint8_t b = 0; if (rr_read(bd + RR_OFF_PRIM_VALUE, &b, 1)) c->armor = b; }
        }
    }
    uint64_t wm = rr_u64(p + RR_OFF_CHAR_WEAPON);
    if (!c->weapon[0] && PL(wm)) {
        uint64_t eq = rr_u64(wm + RR_OFF_WEAPON_ITEM);
        uint64_t ref = PL(eq) ? rr_u64(eq + RR_OFF_WEAPON_ITEM) : 0;
        uint64_t desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
        uint64_t str = PL(desc) ? rr_u64(desc + RR_OFF_DESC_NAME) : 0;
        if (PL(str)) u_string(str, c->weapon, sizeof(c->weapon));
        c->weapon[sizeof(c->weapon) - 1] = 0;
    }
    /* seated in a vehicle: InVehicleModel._entityId is -1 when on foot */
    uint64_t iv = rr_u64(p + RR_OFF_CHAR_INVEH);
    if (PL(iv)) {
        uint64_t eid = rr_u64(iv + RR_OFF_INVEH_ID);
        int v = -1;
        if (PL(eid) && !rr_read(eid + 0x18, &v, sizeof(v))) v = -1;
        c->inveh = (v >= 0) ? 1 : 0;
        c->vehicle_id = v;
        if (c->inveh) {
            uint64_t vt = rr_u64(iv + RR_OFF_INVEH_TYPE);
            uint64_t d = PL(vt) ? rr_u64(vt + 0x18) : 0;
            uint64_t s = PL(d) ? rr_u64(d + 0x10) : 0;
            if (PL(s)) u_string(s, c->veh, sizeof(c->veh));
        }
    }
    uint64_t cr = rr_u64(p + RR_OFF_CHAR_CROUCH);
    if (PL(cr)) {
        uint64_t bd = rr_u64(cr + RR_OFF_CROUCH_BOOL);
        if (PL(bd)) { uint8_t b = 0; if (rr_read(bd + RR_OFF_PRIM_VALUE, &b, 1)) c->crouch = b; }
    }
}

typedef struct { uint64_t lo, hi; volatile LONG count; } SCAN_CTX;
static volatile LONG g_scan_idx;   /* shared across regions in one pass */

#define RR_MAX_REGIONS 32768
#define RR_MAX_HEAP 512
typedef struct { uint64_t base, size; } RR_HEAP;
typedef struct { uint64_t world, battle; int nregions; RR_HEAP regions[RR_MAX_REGIONS]; } BATTLE_SCAN;
static volatile LONG g_battle_scan_busy = 0;
void game_scene_debug(uint64_t* battle, uint64_t* updater, int* scanning) {
    if (battle) *battle=g_battle;
    if (updater) *updater=g_views_updater;
    if (scanning) *scanning=(int)InterlockedCompareExchange(&g_battle_scan_busy,0,0);
}
static char g_dbg[160] = "?";
static RR_HEAP g_regions[RR_MAX_REGIONS];
static int     g_nregions;
static RR_HEAP g_heap[RR_MAX_HEAP];
static int     g_nheap;
static RR_HEAP g_inst_regions[16];   /* regions that produced instances */
static int     g_ninst_regions;

static DWORD WINAPI char_scan_thread(LPVOID param) {
    SCAN_CTX* s = (SCAN_CTX*)param;
    static __declspec(thread) uint8_t buf[0x10000];
    for (uint64_t a = s->lo; a < s->hi && !game_stopping(); a += sizeof(buf)) {
        size_t n = (size_t)((s->hi - a) < sizeof(buf) ? (s->hi - a) : sizeof(buf));
        if (!rr_read(a, buf, n)) continue;
        for (size_t i = 0; i + 8 <= n; i += 8) {
            uint64_t v;
            memcpy(&v, buf + i, 8);
            if (v != g_k_char) continue;
            uint64_t p = a + i;
            if (!PL(rr_u64(p))) continue;
            LONG idx = InterlockedIncrement(&g_scan_idx) - 1;   /* shared across regions */
            if (idx < RR_MAX_PLAYERS) fill_entry(&g_stage[idx], p);
        }
    }
    return 0;
}

static int scan_window(uint64_t lo, uint64_t hi) {
    if (lo >= hi) return 0;
    LONG before = g_scan_idx;          /* the shared counter is the tally */
    SCAN_CTX s[SCAN_THREADS];
    HANDLE th[SCAN_THREADS];
    uint64_t span = (hi - lo) / SCAN_THREADS;
    if (span < 0x10000) span = 0x10000;
    for (int i = 0; i < SCAN_THREADS; i++) {
        s[i].lo = lo + span * (uint64_t)i;
        s[i].hi = (i == SCAN_THREADS - 1) ? hi : lo + span * (uint64_t)(i + 1);
        s[i].count = 0;
        th[i] = CreateThread(NULL, 0, char_scan_thread, &s[i], 0, NULL);
    }
    WaitForMultipleObjects(SCAN_THREADS, th, TRUE, INFINITE);
    for (int i = 0; i < SCAN_THREADS; i++) CloseHandle(th[i]);
    return (int)(g_scan_idx - before);
}

static int cache_from_world(void);
static uint64_t find_world_instance(void);
static DWORD WINAPI battle_scan_worker(LPVOID p);
static void cache_vehicles(void);
static void cache_loot(int kind);
static int views_updater_valid(uint64_t updater, uint64_t battle);

static void adopt_entry(const ENTRY_ROOTS* roots){
    AcquireSRWLockExclusive(&g_scene_bind_lock);
    int changed=roots->world!=g_world||roots->battle!=g_battle||roots->battle_model!=g_battle_model;
    if(changed){
        InterlockedIncrement(&g_scene_generation);
        if(g_cs_ready)EnterCriticalSection(&g_cache_cs);
        g_ncache=g_nvehicles=g_nworld_markers=0;
        g_nloot[0]=g_nloot[1]=0;g_nitem_markers[0]=g_nitem_markers[1]=0;g_loot_world[0]=g_loot_world[1]=0;
        g_loot_stamp[0]=g_loot_stamp[1]=0;g_markers_world=0;g_markers_stamp=0;
        g_vehicle_world=0;++g_vehicle_generation;
        g_nsecurity_cameras=g_nalarm_boxes=g_nhide_objects=0;
        g_security_world=g_alarm_world=g_hide_world=0;
        g_security_stamp=g_alarm_stamp=g_hide_stamp=0;
        g_ncargo_bags=g_ncargo_types=0;g_cargo_world=0;g_cargo_pid=0;g_cargo_stamp=0;
        memset(&g_hide_snapshot,0,sizeof(g_hide_snapshot));
        g_world=roots->world;
        if(g_cs_ready)LeaveCriticalSection(&g_cache_cs);
        InterlockedExchange64((volatile LONG64*)&g_views_updater,0);
        InterlockedExchange64(&g_time_model,0);InterlockedExchange64(&g_time_world,0);
        InterlockedExchange(&g_tick_period,0);
    }
    g_battle=roots->battle;g_battle_model=roots->battle_model;
    g_cam_obj=roots->camera;g_aim_updater=roots->aim;
    if(roots->views)g_views_updater=roots->views;
    g_silent_input=roots->input;g_silent_input_owner=roots->battle_model;
    g_mouse_sensitivity=roots->sensitivity;g_mouse_sensitivity_owner=roots->battle_model;
    if(PL(roots->world))g_k_world=u_klass(roots->world);
    if(roots->camera)g_k_cam=u_klass(roots->camera);
    if(changed)InterlockedIncrement(&g_scene_generation);
    ReleaseSRWLockExclusive(&g_scene_bind_lock);
}

/* Obtain the class from the authoritative live dictionary. Empty or partly
 * streamed rosters need a later retry, not a sweep of the entire heap. */
static void entry_character_class(void){
    if(g_k_char&&class_named(g_k_char,"BattleCharacterModel"))return;
    g_k_char=0;
    uint64_t dict=PL(g_world)?rr_u64(g_world+RR_OFF_WEM_BATTLE_CHARS):0,entries=0;
    int count=0,stride=0;
    if(!PL(dict)||!u_dict(dict,&count,&entries,&stride)||count<1||count>4096||stride!=0x18)return;
    for(int i=0;i<count&&i<64;++i){
        uint64_t object=rr_u64(entries+(uint64_t)i*stride+0x10);
        if(u_is(object,"BattleCharacterModel")){g_k_char=u_klass(object);return;}
    }
}

static int instance_scan(uint64_t lo, uint64_t hi) {
    if (!g_k_char) return 0;
    if (PL(g_world)) {
        int wc = cache_from_world();
        if (wc >= 0) return wc;
        if (wc == -2) {
            /* An incomplete read is not proof that the world was destroyed. */
            if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
            int count = g_ncache;
            if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
            return count;
        }
        /* A recycled world pointer must never turn into a heap-wide roster. */
        g_world = 0;
        if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
        g_ncache = 0;
        g_nvehicles = 0;
        if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
        return 0;
    }
    if (g_k_world) return 0; /* wait for the current world's roster */
    /* Authoritative path: the game's own roster dictionary. Object scanning is
     * only the fallback - it also finds pre-allocated, not-spawned characters,
     * which show up as markers on people who are not in the world. */
    int total = 0;
    if (g_nregions > 0) {
        for (int i = 0; i < g_nregions; i++)
            total += scan_window(g_regions[i].base, g_regions[i].base + g_regions[i].size);
    } else {
        total = scan_window(lo, hi);
    }

    int limit = (total < RR_MAX_PLAYERS) ? total : RR_MAX_PLAYERS;
    int n = 0;
    for (int i = 0; i < limit; i++) {
        if (!g_stage[i].obj) continue;
        if (n != i) g_stage[n] = g_stage[i];
        n++;
    }
    g_stage_n = n;

    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    memcpy(g_cache, g_stage, sizeof(ENT_CACHE) * (size_t)n);
    g_ncache = n;
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);

    if (n) g_anchor = g_cache[0].obj;
    return n;
}

static uint64_t find_camera_scan(void);

/* Refresh the roster on a worker thread so long scans do not block
 * position sampling.
 */
static DWORD WINAPI scan_worker(LPVOID p) {
    (void)p;
    DWORD last_full = GetTickCount();
    DWORD last_camera_scan = GetTickCount() - 5000;
    DWORD last_battle_scan = GetTickCount() - 30000;
    DWORD last_loot_scan = GetTickCount() - 2000;
    DWORD last_markers_scan = GetTickCount() - 2000;
    DWORD last_hide_scan = GetTickCount() - 10000;
    DWORD last_entry_scan = GetTickCount() - 1000;
    DWORD last_entry_success = 0;
    int entry_seen = 0;
    for (;;) {
        /* Loading and reconnects are cheap polls of the current scene roots.
         * A populated roster keeps the normal 500 ms refresh cadence. */
        int ready=PL(g_world)&&g_ncache>0&&PL(g_cam_obj);
        if(game_wait_stop(ready?500:100)) return 0;
        DWORD now = GetTickCount();
        if(InterlockedExchange(&g_refresh_requested,0))last_entry_scan=now-1000;
        if (now - last_entry_scan >= (ready?1000u:250u)) {
            ENTRY_ROOTS roots;
            last_entry_scan = now;
            if (entry_roots(&roots)) {
                last_entry_success = now;
                entry_seen = 1;
                if (roots.world != g_world||roots.battle_model!=g_battle_model) {
                    last_battle_scan = now - 30000;
                    last_camera_scan=now-5000;
                    last_loot_scan=last_markers_scan=now-2000;
                    last_hide_scan=now-10000;
                }
                adopt_entry(&roots);
                entry_character_class();
            }
        }

        /* World objects are recycled during scene changes. Stop publishing the
         * old roster and locate the new one before reading characters again. */
        uint64_t world_class = 0;
        int world_invalid = !PL(g_world);
        if (!world_invalid && rr_read(g_world, &world_class, sizeof(world_class)))
            world_invalid = world_class != g_k_world;
        if (g_k_world && world_invalid) {
            /* Keep the old address as the hint: find_world_instance() looks
             * near it first instead of sweeping the heap. */
            uint64_t was = g_world;
            if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
            g_ncache = 0;
            g_nvehicles = 0;
            if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
            ENTRY_ROOTS empty={0};adopt_entry(&empty);
            if (PL(was)) g_saved_world = was;
        }

        /* A known world always uses its live dictionary, even with zero players.
         * Old instance regions must never override the current scene roster. */
        if(PL(g_world)){
            entry_character_class();
            instance_scan(0, 0);
        }
        /* Legacy discovery is for builds without a reachable UnityEntry. A
         * valid entry with no BattleModel is a menu/loading screen, not a reason
         * to sweep memory and pick up the previous server's objects. */
        if(now-last_full>=10000&&(!entry_seen||now-last_entry_success>=12000)&&
           !(g_entry_pid==g_rr_pid&&u_is(g_entry_object,"UnityEntry"))&&
           (!PL(g_world)||!g_ncache)){
            last_full=now;
            find_heap_regions();
            if(!g_k_char||!class_named(g_k_char,"BattleCharacterModel"))g_k_char=resolve_class("BattleCharacterModel");
            if(!g_k_cam||!class_named(g_k_cam,"BattleCameraModel"))g_k_cam=resolve_camera_class("BattleCameraModel");
            if(!g_k_world||!class_named(g_k_world,"WorldEntitiesModel"))g_k_world=resolve_world_class();
            if(g_k_world)g_world=find_world_instance();
            instance_scan(0,0);
        }
        now = GetTickCount();
        if (PL(g_world) && now - last_hide_scan >= 500) {
            last_hide_scan = now;
            cache_hide_objects();
        }
        int scan_vehicles = br_get()->vehicle_chams || br_get()->show_vehicle_markers;
#ifdef RR_PORT_DIAGNOSTICS
        scan_vehicles |= br_get()->show_vehicles;
#endif
        if (scan_vehicles) cache_vehicles();
        if (br_get()->enabled && br_get()->camera_esp) cache_security_cameras();
        if (br_get()->enabled && br_get()->alarm_esp) cache_alarm_boxes();
        if (br_get()->enabled && (br_get()->cargo_esp||br_get()->show_dropped_loot)) cache_cargo_bags();
        if ((br_get()->show_loot || br_get()->show_loot_nodes || br_get()->cargo_esp) && now - last_loot_scan >= (br_get()->cargo_esp?500u:2000u)) {
            last_loot_scan = now;
            if (br_get()->show_loot || br_get()->cargo_esp) cache_loot(1);
            if (br_get()->show_loot_nodes || br_get()->cargo_esp) cache_loot(2);
        }

        if ((br_get()->show_containers || br_get()->show_doors || br_get()->show_vehicle_loot) && now - last_markers_scan >= 2000) {
            last_markers_scan = now;
            cache_world_markers();
        }

        /* Resolve the scene's slot table on the background worker, once per
         * world. Validate the world link whenever the cached object is used. */
        now = GetTickCount();
        if (PL(g_views_updater) && PL(g_battle) && !views_updater_valid(g_views_updater, g_battle)) {
            InterlockedExchange64((volatile LONG64*)&g_views_updater, 0);
            last_battle_scan = now - 30000;
        }
        if (PL(g_aim_updater) && (rr_u64(g_aim_updater + RR_OFF_AIM_BATTLE) != g_battle ||
            !class_named(rr_u64(g_aim_updater), "BattleAimTargetUpdater")))
            InterlockedExchange64((volatile LONG64*)&g_aim_updater, 0);
        if (PL(g_world) && (!PL(g_battle) || rr_u64(g_battle + RR_OFF_BATTLE_WORLD) != g_world ||
            !PL(g_views_updater) || !PL(g_aim_updater)) &&
            (!entry_seen||now-last_entry_success>=12000)&&
            now - last_battle_scan >= 30000 &&
            InterlockedCompareExchange(&g_battle_scan_busy, 1, 0) == 0) {
            last_battle_scan = now;
            BATTLE_SCAN* scan = (BATTLE_SCAN*)malloc(sizeof(*scan));
            if (scan) {
                scan->world = g_world; scan->battle = g_battle; scan->nregions = g_nregions;
                memcpy(scan->regions, g_regions, sizeof(RR_HEAP) * (size_t)g_nregions);
                HANDLE thread = CreateThread(NULL, 0, battle_scan_worker, scan, 0, NULL);
                if (thread) CloseHandle(thread);
                else { free(scan); InterlockedExchange(&g_battle_scan_busy, 0); }
            } else InterlockedExchange(&g_battle_scan_busy, 0);
        }

        /* The active battle model owns the actual camera; a proximity scan can
         * otherwise select a dormant camera that happens to be nearby. */
        if (PL(g_views_updater) && PL(g_battle) &&
            views_updater_valid(g_views_updater, g_battle) && rr_u64(g_battle + RR_OFF_BATTLE_WORLD) == g_world) {
            uint64_t model = rr_u64(g_views_updater + RR_OFF_VIEWS_MODEL);
            uint64_t timing = rr_u64(model + 0x38);
            if (u_is(timing, "TimeModel")) {
                InterlockedExchange64(&g_time_model, (LONG64)timing);
                InterlockedExchange64(&g_time_world, (LONG64)g_world);
            }
            uint64_t scene_camera = rr_u64(model + RR_OFF_BATTLE_CAMERA);
            if (model==g_battle_model&&camera_validate(scene_camera)) g_cam_obj = scene_camera;
        }
        if(u_is(g_battle_model,"BattleModel")&&rr_u64(g_battle_model+RR_OFF_BATTLE_ENTITIES)==g_battle&&
           rr_u64(g_battle+RR_OFF_BATTLE_WORLD)==g_world){
            uint64_t active_camera=rr_u64(g_battle_model+RR_OFF_BATTLE_CAMERA);
            if(camera_validate(active_camera))g_cam_obj=active_camera;
        }
        int camera_state = camera_near_local(g_cam_obj);
        now = GetTickCount();
        if (g_ncache && camera_state == 0 && !u_is(g_battle_model,"BattleModel") && now - last_camera_scan >= 5000) {
            last_camera_scan = now;
            find_heap_regions(); /* scene changes can allocate new regions */
            g_cam_obj = find_camera_scan();
            camera_state = camera_near_local(g_cam_obj);
            if (camera_state == 1) runtime_save();
        }
        char msg[96];
        snprintf(msg, sizeof(msg), "characters=%d camera=%s ex=%ld [%s]", g_ncache,
                 camera_state == 1 ? "model" : "local",
                 (long)InterlockedCompareExchange(&g_ex_count, 0, 0),
                 g_dbg);
        set_status("%s", msg);
    }
    return 0;
}

/* Camera scan. */

typedef struct { uint64_t lo, hi; volatile LONG found; uint64_t addr; } CAM_CTX;

static DWORD WINAPI cam_scan_thread(LPVOID param) {
    CAM_CTX* c = (CAM_CTX*)param;
    static __declspec(thread) uint8_t buf[0x10000];
    for (uint64_t a = c->lo; a < c->hi; a += sizeof(buf)) {
        if (InterlockedCompareExchange(&c->found, 0, 0)) return 0;
        size_t n = (size_t)((c->hi - a) < sizeof(buf) ? (c->hi - a) : sizeof(buf));
        if (!rr_read(a, buf, n)) continue;
        for (size_t i = 0; i + 8 <= n; i += 8) {
            uint64_t v;
            memcpy(&v, buf + i, 8);
            if (v != g_k_cam) continue;
            uint64_t p = a + i;
            if (camera_validate(p)) { c->addr = p; InterlockedExchange(&c->found, 1); return 0; }
        }
    }
    return 0;
}

static uint64_t find_camera_scan(void) {
    if (!g_k_cam) return 0;

    /* Use distance from the local player as a camera-selection heuristic to
     * reduce matches on dormant preview cameras.
     */
    float lp[3];
    int have_lp = 0;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    for (int i = 0; i < g_ncache; i++) {
        if (!g_cache[i].local) continue;
        if (rr_read(g_cache[i].tr + RR_OFF_CTM_X, lp, sizeof(lp))) have_lp = 1;
        break;
    }
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    if (!have_lp) return 0;

    uint64_t best = 0;
    float best_d = 1e30f;
    static uint8_t buf[0x10000];
    /* The live camera usually shares the active world's heap neighborhood.
     * Search it first; fall back to all regions when it is elsewhere. */
    for (int pass = 0; pass < 2; ++pass) {
      uint64_t radius = 512ULL << 20;
      uint64_t near_lo = g_world > radius ? g_world - radius : 0;
      uint64_t near_hi = g_world + radius;
      for (int r = 0; r < g_nregions; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        if (pass == 0 && PL(g_world)) {
            if (lo < near_lo) lo = near_lo;
            if (hi > near_hi) hi = near_hi;
            if (lo >= hi) continue;
        } else if (pass == 0) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != g_k_cam) continue;
                uint64_t c = a + i;
                if (!camera_validate(c)) continue;
                float cp[3];
                if (!rr_read(c + RR_OFF_CAM_POS, cp, sizeof(cp))) continue;
                float d;
                if (have_lp) {
                    float dx = cp[0] - lp[0], dy = cp[1] - lp[1], dz = cp[2] - lp[2];
                    d = sqrtf(dx * dx + dy * dy + dz * dz);
                } else {
                    d = 0.0f;              /* no local entity: first valid wins */
                }
                if (d < best_d) { best_d = d; best = c; }
            }
        }
      }
      if (best && best_d < 30.0f) break;
    }
    if (best_d >= 30.0f) best = 0;
    if (best) snprintf(g_dbg, sizeof(g_dbg), "cam=%llX d=%.1f", (unsigned long long)best, best_d);
    return best;
}

/* World/dictionary. */
/* The authoritative roster is WorldEntitiesModel._battleCharacters (+0x18).
 * Scanning for character objects also finds the pre-allocated "not spawned"
 * set, which reads as markers on people who are not in the world. */

static int dict_looks_valid(uint64_t dict) {
    if (!PL(dict)) return 0;
    uint64_t k = u_klass(dict);
    if (!PL(k)) return 0;
    char nm[64];
    if (!u_class_name(k, nm, sizeof(nm))) return 0;
    return strstr(nm, "Dictionary") != NULL;
}

static int probe_world_class(uint64_t klass) {
    static uint8_t buf[0x10000];
    for (int r = 0; r < g_nregions; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != klass) continue;
                if (dict_looks_valid(rr_u64(a + i + 0x18))) return 1;
            }
        }
    }
    return 0;
}

static uint64_t resolve_world_class(void) {
    collect_hits("WorldEntitiesModel");
    if (!g_nhits) return 0;
    collect_candidates("WorldEntitiesModel");
    for (int i = 0; i < g_ncands; i++)
        if (probe_world_class(g_cands[i])) return g_cands[i];
    return 0;
}

/* Scan one address range for a world instance. Split out so the hinted pass
 * below reuses exactly the same validation rather than keeping a second copy. */
static uint64_t world_scan_range(uint64_t lo, uint64_t hi) {
    if (!g_k_world || hi <= lo) return 0;
    static __declspec(thread) uint8_t buf[0x10000];
    uint64_t best = 0;
    LONG best_n = -1;
    int best_local = 0;
    for (int r = 0; r < g_nregions; r++) {
        uint64_t rlo = g_regions[r].base, rhi = rlo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        if (rhi <= lo || rlo >= hi) continue;
        uint64_t a0 = (rlo > lo ? rlo : lo) & ~(uint64_t)7;
        uint64_t a1 = rhi < hi ? rhi : hi;
        for (uint64_t a = a0; a < a1; a += sizeof(buf)) {
            size_t sz = (size_t)((a1 - a) < sizeof(buf) ? (a1 - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != g_k_world) continue;
                uint64_t w = a + i;
                uint64_t dict = rr_u64(w + RR_OFF_WEM_BATTLE_CHARS);
                if (!dict_looks_valid(dict)) continue;
                int n = 0, stride = 0, live = 0, has_local = 0;
                uint64_t entries = 0;
                if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18) continue;
                for (int k = 0; k < n; ++k) {
                    uint64_t obj = rr_u64(entries + (uint64_t)k * stride + 0x10);
                    if (!PL(obj) || rr_u64(obj) != g_k_char) continue;
                    ++live;
                    if (PL(rr_u64(obj + RR_OFF_CHAR_PBM))) has_local = 1;
                }
                if (has_local > best_local || (has_local == best_local && live > best_n)) {
                    best_local = has_local; best_n = live; best = w;
                }
            }
        }
    }
    return best_local ? best : 0;
}

/* Choose a validated world candidate using its roster size.
 * Search near the previous address first because scene replacements may be
 * allocated nearby; fall back to committed regions if the local search fails.
 * This is a discovery heuristic, not proof that a candidate is active.
 */
static uint64_t find_world_instance(void) {
    if (!g_k_world) return 0;
    /* Only trust the saved address when it came from this same process: after
     * a game restart it is a stale pointer into a dead heap and the window
     * sweep would be wasted work. */
    uint64_t hint = PL(g_world) ? g_world
                                : (g_saved_pid == g_rr_pid ? g_saved_world : 0);
    if (PL(hint)) {
        const uint64_t window = 0x08000000ull;   /* 128 MB either side */
        uint64_t lo = hint > window ? hint - window : 0;
        uint64_t found = world_scan_range(lo, hint + window);
        if (found) return found;
    }
    uint64_t lo = ~(uint64_t)0, hi = 0;
    for (int r = 0; r < g_nregions; r++) {
        if (g_regions[r].size < 0x1000) continue;
        if (g_regions[r].base < lo) lo = g_regions[r].base;
        uint64_t end = g_regions[r].base + g_regions[r].size;
        if (end > hi) hi = end;
    }
    return hi > lo ? world_scan_range(lo, hi) : 0;
}

/* Fill the cache from the roster dictionary. */
/* Battle scene entities. */
/* BattleEntitiesModel is the scene-level container: it holds the entity map at
 * +0x50, a reference to the world entities model at +0x60 and the local player
 * at +0xD0. Reading that map avoids depending on which WorldEntitiesModel
 * instance happens to be current. */
static uint64_t g_k_battle = 0;

static int views_updater_valid(uint64_t updater, uint64_t battle) {
    if (!PL(updater) || !PL(battle) || rr_u64(updater + RR_OFF_VIEWS_BATTLE) != battle ||
        !class_named(rr_u64(updater), "BattleEntitiesUpdater")) return 0;
    uint64_t model=rr_u64(updater+RR_OFF_VIEWS_MODEL);
    if (!PL(model) || !class_named(rr_u64(model), "BattleModel") || rr_u64(model+RR_OFF_BATTLE_ENTITIES)!=battle) return 0;
    uint64_t aim=rr_u64(model+RR_OFF_BATTLE_AIM);
    return PL(aim) && class_named(rr_u64(aim), "AimTargetModel");
}

typedef struct { uint64_t needle, world, result; int updater; volatile LONG found; } SCENE_SEARCH;
typedef struct { SCENE_SEARCH* shared; uint64_t lo, hi; } SCENE_RANGE;
static DWORD WINAPI scene_search_thread(LPVOID arg) {
    SCENE_RANGE* range=(SCENE_RANGE*)arg; SCENE_SEARCH* q=range->shared;
    static __declspec(thread) uint8_t buf[0x10000];
    for (uint64_t a=range->lo; a<range->hi && !game_stopping(); a+=sizeof(buf)) {
        if (InterlockedCompareExchange(&q->found,0,0) || q->world!=g_world) break;
        size_t n=(size_t)((range->hi-a)<sizeof(buf)?range->hi-a:sizeof(buf));
        if (!rr_read(a,buf,n)) continue;
        for (size_t i=0;i+8<=n;i+=8) {
            uint64_t value; memcpy(&value,buf+i,8);
            uint64_t off=q->updater==2?RR_OFF_AIM_BATTLE:(q->updater?RR_OFF_VIEWS_BATTLE:RR_OFF_BATTLE_WORLD);
            if (value!=q->needle || a+i<off) continue;
            uint64_t obj=a+i-off;
            int valid=q->updater==2 ? (class_named(rr_u64(obj),"BattleAimTargetUpdater") &&
                                      class_named(rr_u64(rr_u64(obj+RR_OFF_AIM_BRAIN)),"CinemachineBrain"))
                : q->updater ? (views_updater_valid(obj,q->needle) && PL(rr_u64(obj+RR_OFF_VIEWS_CHARACTERS)))
                : (class_named(rr_u64(obj),"BattleEntitiesModel") && PL(rr_u64(obj+RR_OFF_BATTLE_SLOTS)));
            if (valid && q->world==g_world && InterlockedCompareExchange(&q->found,1,0)==0) { q->result=obj; return 0; }
        }
    }
    return 0;
}
static uint64_t scene_search(const BATTLE_SCAN* scan, uint64_t needle, int updater) {
    if (!PL(needle)) return 0;
    for (int pass=0;pass<2 && !game_stopping();++pass) for (int r=0;r<scan->nregions && !game_stopping();++r) {
        uint64_t lo=scan->regions[r].base, hi=lo+scan->regions[r].size;
        uint64_t nearlo=needle>0x40000000ULL?needle-0x40000000ULL:0, nearhi=needle+0x40000000ULL;
        if (pass==0) { if (lo<nearlo) lo=nearlo; if (hi>nearhi) hi=nearhi; }
        else if (lo>=nearlo && hi<=nearhi) continue;
        if (hi<=lo || hi-lo<8) continue;
        SCENE_SEARCH q={0}; q.needle=needle; q.world=scan->world; q.updater=updater;
        if (hi-lo < 0x100000) {
            SCENE_RANGE one={&q,lo,hi}; scene_search_thread(&one);
            if (q.result) return q.result;
            if (scan->world!=g_world) return 0;
            continue;
        }
        SCENE_RANGE ranges[SCAN_THREADS]; HANDLE threads[SCAN_THREADS]={0};
        uint64_t words=(hi-lo)/8;
        for (int i=0;i<SCAN_THREADS;++i) {
            ranges[i].shared=&q; ranges[i].lo=lo+(words*(uint64_t)i/SCAN_THREADS)*8;
            ranges[i].hi=lo+(words*(uint64_t)(i+1)/SCAN_THREADS)*8;
            threads[i]=CreateThread(NULL,0,scene_search_thread,&ranges[i],0,NULL);
            if (!threads[i]) scene_search_thread(&ranges[i]);
        }
        for (int i=0;i<SCAN_THREADS;++i) if (threads[i]) { WaitForSingleObject(threads[i],INFINITE); CloseHandle(threads[i]); }
        if (q.result) return q.result;
        if (scan->world!=g_world) return 0;
    }
    return 0;
}
static uint64_t find_battle_for_world(const BATTLE_SCAN* scan) { return scene_search(scan,scan->world,0); }
static uint64_t find_views_updater(const BATTLE_SCAN* scan, uint64_t battle) { return scene_search(scan,battle,1); }

static DWORD WINAPI battle_scan_worker(LPVOID p) {
    BATTLE_SCAN* scan = (BATTLE_SCAN*)p;
    uint64_t battle = scan->battle;
    if (!PL(battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != scan->world)
        battle = find_battle_for_world(scan);
    if (battle && scan->world == g_world) {
        InterlockedExchange64((volatile LONG64*)&g_battle, (LONG64)battle);
        uint64_t updater = find_views_updater(scan, battle);
        if (updater && scan->world == g_world && battle == g_battle)
            InterlockedExchange64((volatile LONG64*)&g_views_updater, (LONG64)updater);
        uint64_t aim = scene_search(scan, battle, 2);
        if (aim && scan->world == g_world && battle == g_battle)
            InterlockedExchange64((volatile LONG64*)&g_aim_updater, (LONG64)aim);
    }
    free(scan);
    InterlockedExchange(&g_battle_scan_busy, 0);
    return 0;
}

/* Match both entity IDs before using the roster identity. */
static void cache_roster_identity(ENT_CACHE* stage, int count) {
    uint64_t battle = g_battle;
    if (!PL(battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != g_world) return;
    uint64_t slots = rr_u64(battle + RR_OFF_BATTLE_SLOTS);
    uint64_t dict = PL(slots) ? rr_u64(slots + 0x18) : 0;
    int n = 0, stride = 0; uint64_t entries = 0;
    if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18) return;
    for (int i = 0; i < n; ++i) {
        uint8_t e[0x18];
        if (!rr_read(entries + (uint64_t)i * 0x18, e, sizeof(e))) continue;
        int32_t key; uint64_t slot;
        memcpy(&key, e + 8, 4); memcpy(&slot, e + 0x10, 8);
        if (!PL(slot)) continue;
        int j; for (j = 0; j < count && stage[j].id != key; ++j) {}
        if (j == count) continue;
        uint64_t data = rr_u64(slot + 0x10);
        uint64_t idref = PL(data) ? rr_u64(data + 0x20) : 0;
        int32_t id = -1;
        if (!PL(idref) || !rr_read(idref + 0x18, &id, sizeof(id)) || id != key) continue;
        uint64_t description=rr_u64(slot+RR_OFF_SLOT_DESC);
        if(u_is(description,"BattleCharacterSlotDescription"))stage[j].roster_slot=description;
        uint64_t public_id=rr_u64(data+RR_OFF_SLOT_PUBLIC_ID);int64_t value=0;
        if(rr_social_public_id_data(public_id)&&rr_read(public_id+RR_OFF_PRIM_VALUE,&value,8)&&value>0)stage[j].public_id=value;
        uint64_t ref = rr_u64(data + 0x30); /* BattleCharacterSlotData.Nickname */
        uint64_t str = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
        if (PL(str)) u_string(str, stage[j].name, sizeof(stage[j].name));
        ref = rr_u64(data + 0x38); /* BattleCharacterSlotData.ClanTag */
        str = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
        if (PL(str)) u_string(str, stage[j].clan_tag, sizeof(stage[j].clan_tag));
    }
}

/* Link each roster ID to its character view and the four animated transforms
 * explicitly exposed by the head and torso view components. */
#include "rr_preview.h"
static uint64_t preview_client(uint64_t object,int depth,int* budget){
    if(!PL(object)||depth>8||--*budget<0)return 0;
    uint64_t klass=rr_u64(object);
    if(class_named(klass,"CharacterRenderersVisibleViewUpdater"))return rr_u64(object+0x10);
    if(class_named(klass,"BattleCharacterEntityViewUpdater"))return preview_client(rr_u64(object+0x10),depth+1,budget);
    if(class_named(klass,"BattleCharacterSexEntityViewUpdater"))return preview_client(rr_u64(object+0xB0),depth+1,budget);
    if(class_named(klass,"CharacterAndWeaponRenderersVisibleViewUpdater")){
        uint64_t found=preview_client(rr_u64(object+0x10),depth+1,budget);
        return found?found:preview_client(rr_u64(object+0x18),depth+1,budget);
    }
    if(class_named(klass,"CompositeUpdater")){
        uint64_t list=rr_u64(object+0x10),items=rr_u64(list+0x10);int n=rr_i32(list+0x18);
        if(!PL(items)||n<0||n>256||rr_i32(items+0x18)<n)return 0;
        for(int i=0;i<n&&*budget>0;++i){uint64_t found=preview_client(rr_u64(items+0x20+i*8),depth+1,budget);if(found)return found;}
    }
    return 0;
}
static int preview_object_name(uint64_t object,const char* type,char* name,size_t size){
    name[0]=0;if(!PL(object)||!class_named(rr_u64(object),type))return 0;
    uint64_t native=rr_u64(object+0x10);
    if(!PL(native)||!ascii_at(rr_u64(native+0x20),name,size))return 0;
    for(size_t i=0;name[i];++i)if(!((name[i]>='a'&&name[i]<='z')||(name[i]>='A'&&name[i]<='Z')||
        (name[i]>='0'&&name[i]<='9')||name[i]=='_'||name[i]=='-'||name[i]==' '||name[i]=='.')){name[0]=0;return 0;}
    return 1;
}
static int preview_attachment(uint64_t transform,float* placement){
    uint64_t native=PL(transform)?rr_u64(transform+0x10):0,h=PL(native)?rr_u64(native+0x28):0;
    int index=PL(native)?rr_i32(native+0x30):-1,count=PL(h)?rr_i32(h+0x10):0;
    uint64_t matrices=PL(h)?rr_u64(h+0x18):0,parents=PL(h)?rr_u64(h+0x20):0,pointers=PL(h)?rr_u64(h+0x30):0;
    if(!PL(matrices)||!PL(parents)||!PL(pointers)||count<1||count>2048||index<0||index>=count||rr_u64(pointers+(uint64_t)index*8)!=native)return 0;
    MESH_TRS chain[16];int depth=0;
    while(index>=0&&index<count&&depth<16){
        uint64_t current=rr_u64(pointers+(uint64_t)index*8),object=PL(current)?rr_u64(current+0x20):0;char name[96]={0};int mapped=-1;
        if(PL(object)&&ascii_at(rr_u64(object+0x50),name,sizeof(name)))for(int b=0;b<RR_CHAM_BONES;++b)if(!strcmp(name,rr_cham_bones[b].name)){mapped=b;break;}
        if(mapped>=0){
            const float* bind=rr_cham_bones[mapped].bind;
            for(int row=0;row<3;++row){for(int col=0;col<3;++col)placement[row*4+col]=bind[col*4+row];placement[row*4+3]=0;for(int col=0;col<3;++col)placement[row*4+3]-=placement[row*4+col]*bind[col*4+3];}
            for(int child=depth-1;child>=0;--child){
                const MESH_TRS* t=&chain[child];float x=t->q[0],y=t->q[1],z=t->q[2],w=t->q[3];
                float local[12]={(1-2*y*y-2*z*z)*t->s[0],(2*x*y-2*z*w)*t->s[1],(2*x*z+2*y*w)*t->s[2],t->p[0],
                    (2*x*y+2*z*w)*t->s[0],(1-2*x*x-2*z*z)*t->s[1],(2*y*z-2*x*w)*t->s[2],t->p[1],
                    (2*x*z-2*y*w)*t->s[0],(2*y*z+2*x*w)*t->s[1],(1-2*x*x-2*y*y)*t->s[2],t->p[2]};
                float result[12];for(int row=0;row<3;++row)for(int col=0;col<4;++col){float v=col==3?placement[row*4+3]:0;for(int k=0;k<3;++k)v+=placement[row*4+k]*local[k*4+col];result[row*4+col]=v;}memcpy(placement,result,sizeof(result));
            }
            for(int i=0;i<12;++i)if(!isfinite(placement[i])||fabsf(placement[i])>4)return 0;
            return 1;
        }
        MESH_TRS* t=&chain[depth];if(!rr_read(matrices+(uint64_t)index*sizeof(*t),t,sizeof(*t)))return 0;
        float norm=0;for(int i=0;i<4;++i){if(!isfinite(t->q[i]))return 0;norm+=t->q[i]*t->q[i];}if(norm<.9f||norm>1.1f)return 0;
        for(int i=0;i<3;++i)if(!isfinite(t->p[i])||fabsf(t->p[i])>3||!isfinite(t->s[i])||t->s[i]<=0||t->s[i]>4)return 0;
        ++depth;index=rr_i32(parents+(uint64_t)index*4);
    }
    return 0;
}
int game_local_preview(RR_LOCAL_PREVIEW* out){
    static RR_LOCAL_PREVIEW cached;static SRWLOCK lock=SRWLOCK_INIT;static DWORD at;static uint64_t cached_view,client;
    if(!out)return 0;AcquireSRWLockExclusive(&lock);
    DWORD now=GetTickCount();
    if(at&&now-at<500&&cached.pid==g_rr_pid){*out=cached;ReleaseSRWLockExclusive(&lock);return out->valid;}
    at=now;RR_LOCAL_PREVIEW next;memset(&next,0,sizeof(next));next.version=2;next.stamp=now;next.pid=g_rr_pid;next.health=-1;next.armor=-1;
    ENT_CACHE local;memset(&local,0,sizeof(local));
    if(g_cs_ready)EnterCriticalSection(&g_cache_cs);
    for(int i=0;i<g_ncache;++i)if(g_cache[i].local==RR_LOCAL_CONFIRMED){local=g_cache[i];break;}
    if(g_cs_ready)LeaveCriticalSection(&g_cache_cs);
    uint64_t world=g_world,updater=g_views_updater,entries=0,view=0;int n=0,stride=0;
    if(!local.obj||!views_updater_valid(updater,g_battle)||!u_dict(rr_u64(updater+RR_OFF_VIEWS_CHARACTERS),&n,&entries,&stride)||n<0||n>4096||stride!=0x18)goto done;
    for(int i=0;i<n;++i){uint64_t entry=entries+(uint64_t)i*stride;if(rr_i32(entry+8)==local.id){view=rr_u64(entry+0x10);break;}}
    if(!PL(view)||!class_named(rr_u64(view),"BattleCharacterEntityView"))goto done;
    uint64_t custom=rr_u64(view+0xB8),model=rr_u64(custom+0xD8),colors=rr_u64(custom+0xD0);
    if(!PL(custom)||!class_named(rr_u64(custom),"CharacterCustomizationView")||!PL(model)||!class_named(rr_u64(model),"CharacterCustomizationViewModel"))goto done;
    if(view!=cached_view||cached.pid!=g_rr_pid||cached.entity!=local.id){client=0;cached_view=view;}
    if(!PL(client)){
        uint64_t updates=0;int count=0,step=0;
        if(u_dict(rr_u64(updater+0x38),&count,&updates,&step)&&count>=0&&count<=4096&&step==0x18)
            for(int i=0;i<count;++i){uint64_t entry=updates+(uint64_t)i*step;if(rr_i32(entry+8)==local.id){int budget=256;client=preview_client(rr_u64(entry+0x10),0,&budget);break;}}
    }
    uint64_t customization=PL(client)?rr_u64(client+0x100):0;unsigned char visible[7]={1,1,1,0,0,0,0};
    if(PL(customization)&&class_named(rr_u64(customization),"CharacterCustomizationModel"))rr_read(customization+0x10,visible,sizeof(visible));
    static const int matOffsets[]={0x78,0x80,0xA8,0x88,0x90,0x98,0x98,0x68,0x70,0xA0,0xB0};
    for(int part=0;part<RR_PREVIEW_PARTS;++part){
        if((part==2&&!visible[1])||(part==9&&!visible[0])||(part==10&&!visible[2])||(part==3&&visible[6]))continue;
        uint64_t array=rr_u64(model+0x10+part*8);int length=PL(array)?rr_i32(array+0x18):0;
        if(length<1||length>12)continue;
        RR_PREVIEW_PART* p=&next.part[part];if(!preview_object_name(rr_u64(array+0x20),"Mesh",p->mesh,sizeof(p->mesh)))continue;
        for(int c=0;c<4;++c)p->skin[c]=p->tint[c]=1;
        for(int c=0;c<3;++c)p->scale[c]=1;
        uint64_t mat=rr_u64(model+matOffsets[part]);
        if(part==0||part==1||part==3||part==10){
            int count=PL(mat)?rr_i32(mat+0x18):0;if(count>0&&count<=RR_PREVIEW_MATERIALS){p->materials=count;for(int m=0;m<count;++m)preview_object_name(rr_u64(mat+0x20+m*8),"Material",p->material[m],sizeof(p->material[m]));}
        }else {p->materials=preview_object_name(mat,"Material",p->material[0],sizeof(p->material[0]));}
        if(PL(colors)&&class_named(rr_u64(colors),"CustomizationColorModel")){
            rr_read(colors+0x10,p->skin,sizeof(p->skin));
            int offset=part==0||part==8?0xA0:part==3||part==7?0x20:part==5?0x150:0;
            if(offset)rr_read(colors+offset,p->tint,sizeof(p->tint));
        }
        for(int c=0;c<4;++c){if(!isfinite(p->skin[c])||p->skin[c]<0||p->skin[c]>4)p->skin[c]=1;if(!isfinite(p->tint[c])||p->tint[c]<0||p->tint[c]>4)p->tint[c]=1;}
        if(part==10){rr_read(model+0x160,p->offset,sizeof(p->offset));rr_read(model+0x16C,p->scale,sizeof(p->scale));p->offset[1]+=rr_cham_bones[RR_RIG_M_HEAD_2_JNT].joint[1];}
        if(part==9){float bodyOffset[3]={0};rr_read(model+0x130,bodyOffset,sizeof(bodyOffset));rr_read(model+0x13C,p->offset,sizeof(p->offset));rr_read(model+0x148,p->angles,sizeof(p->angles));for(int c=0;c<3;++c)p->offset[c]+=rr_cham_bones[RR_RIG_BAG_JNT].joint[c]+bodyOffset[c];}
        if(part==9||part==10)p->placed=preview_attachment(rr_u64(custom+(part==9?0x40:0x50)),p->placement);
        if(part==3||part==0)p->offset[1]+=rr_cham_bones[RR_RIG_M_HEAD_2_JNT].joint[1];
        for(int c=0;c<3;++c){if(!isfinite(p->offset[c])||fabsf(p->offset[c])>3)p->offset[c]=0;if(!isfinite(p->scale[c])||p->scale[c]<=0||p->scale[c]>4)p->scale[c]=1;if(!isfinite(p->angles[c])||fabsf(p->angles[c])>360)p->angles[c]=0;}
        ++next.parts;
    }
    if(!next.part[1].mesh[0]||!next.part[4].mesh[0]||g_world!=world||g_views_updater!=updater)goto done;
    next.valid=1;next.entity=local.id;next.armor=local.armor;
    uint64_t data=rr_u64(local.obj+RR_OFF_CHAR_DATA),private_data=PL(data)?rr_u64(data+RR_OFF_DATA_PRIVATE):0;
    if(u_is(private_data,"BattleCharacterPrivateData")){uint64_t health=rr_u64(private_data+RR_OFF_PRIVATE_HEALTH);int value=-1;if(u_is(health,"IntData")&&rr_read(health+RR_OFF_PRIM_VALUE,&value,sizeof(value))&&value>=0&&value<=10000)next.health=value;}
    memcpy(next.name,local.name,sizeof(next.name)<sizeof(local.name)?sizeof(next.name):sizeof(local.name));next.name[sizeof(next.name)-1]=0;
    memcpy(next.role,local.role,sizeof(next.role));memcpy(next.weapon,local.weapon,sizeof(next.weapon));
done:
    cached=next;*out=next;ReleaseSRWLockExclusive(&lock);return out->valid;
}

static void cache_mesh_views(ENT_CACHE* stage, int count) {
    static ENT_CACHE previous[RR_MAX_PLAYERS];
    int previous_count=0;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    previous_count=g_ncache;
    if (previous_count>0) memcpy(previous,g_cache,(size_t)previous_count*sizeof(previous[0]));
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    uint64_t updater = g_views_updater, battle = g_battle;
    if (!views_updater_valid(updater, battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != g_world) goto retain;
    uint64_t dict = rr_u64(updater + RR_OFF_VIEWS_CHARACTERS), entries = 0;
    int n = 0, stride = 0;
    if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18) goto retain;
    for (int i = 0; i < n; ++i) {
        uint8_t e[0x18]; int32_t key; uint64_t view;
        if (!rr_read(entries + (uint64_t)i * 0x18, e, sizeof(e))) continue;
        memcpy(&key, e + 8, 4); memcpy(&view, e + 0x10, 8);
        if (!PL(view)) continue;
        int j; for (j = 0; j < count && stage[j].id != key; ++j) {}
        if (j == count || !class_named(rr_u64(view), "BattleCharacterEntityView")) continue;
        uint64_t anim = rr_u64(view + 0x28);
        uint64_t head = PL(anim) ? rr_u64(anim + 0x28) : 0;
        uint64_t torso = PL(anim) ? rr_u64(anim + 0x30) : 0;
        if (!PL(head) || !PL(torso)) continue;
        uint64_t transforms[5] = { rr_u64(head + 0x28), rr_u64(head + 0x20),
                                   rr_u64(torso + 0x30), rr_u64(torso + 0x28), rr_u64(torso + 0x20) };
        uint64_t hierarchy = 0, natives[5]; int indices[5]; int ok = 1;
        for (int k = 0; k < 5; ++k) {
            uint64_t native = PL(transforms[k]) ? rr_u64(transforms[k] + 0x10) : 0;
            uint64_t h = PL(native) ? rr_u64(native + 0x28) : 0;
            int idx = PL(native) ? rr_i32(native + 0x30) : -1;
            int capacity=PL(h)?rr_i32(h+0x10):0;
            uint64_t pointers=PL(h)?rr_u64(h+0x30):0;
            if (!PL(h) || (k && h != hierarchy) || capacity<1 || capacity>2048 || idx<0 || idx>=capacity ||
                !PL(pointers) || rr_u64(pointers+(uint64_t)idx*8)!=native) { ok = 0; break; }
            hierarchy = h; indices[k] = idx; natives[k]=native;
        }
        if (ok) {
            stage[j].mesh_h = hierarchy; memcpy(stage[j].mesh_idx, indices, sizeof(indices));
            memcpy(stage[j].mesh_native,natives,sizeof(natives));
            stage[j].mesh_view_at = GetTickCount();
            if ((br_get()->show_skeleton || br_get()->cham_on || br_get()->aa_on || br_get()->mb_on) && (!stage[j].local || br_get()->show_self)) {
                const ENT_CACHE* old=NULL;
                for (int q=0;q<previous_count;++q)
                    if (previous[q].obj==stage[j].obj && previous[q].mesh_h==hierarchy && previous[q].cham_ready) { old=&previous[q]; break; }
                cache_cham_rig(&stage[j],old);
            }
        }
    }
retain:
    /* A partial dictionary/rig refresh should not make a rendered character
     * jump back to its 20 Hz network position. Retain only a recent mapping
     * for the same object and verify all native slots before reusing it. */
    for (int j=0; j<count; ++j) {
        if (stage[j].mesh_h && stage[j].cham_ready) continue;
        for (int q=0; q<previous_count; ++q) {
            const ENT_CACHE* old=&previous[q];
            if (old->obj!=stage[j].obj || old->id!=stage[j].id ||
                !old->mesh_view_at || GetTickCount()-old->mesh_view_at>1500 || !PL(old->mesh_h)) continue;
            if (stage[j].mesh_h && (stage[j].mesh_h!=old->mesh_h ||
                stage[j].mesh_native[0]!=old->mesh_native[0])) break;
            int capacity=rr_i32(old->mesh_h+0x10);
            uint64_t slots=rr_u64(old->mesh_h+0x30);
            if (capacity<1 || capacity>2048 || !PL(slots)) break;
            int valid=1;
            for (int k=0; k<5; ++k) {
                int idx=old->mesh_idx[k];
                if (idx<0 || idx>=capacity || !PL(old->mesh_native[k]) ||
                    rr_u64(slots+(uint64_t)idx*8)!=old->mesh_native[k]) { valid=0; break; }
            }
            if (!valid) break;
            if (!stage[j].mesh_h) {
                stage[j].mesh_h=old->mesh_h;
                memcpy(stage[j].mesh_idx,old->mesh_idx,sizeof(old->mesh_idx));
                memcpy(stage[j].mesh_native,old->mesh_native,sizeof(old->mesh_native));
                stage[j].mesh_view_at=old->mesh_view_at;
            }
            if (old->cham_ready) {
                /* The five torso anchors cannot validate the other 89 joints.
                 * Recheck the complete palette before retaining a full rig. */
                ENT_CACHE validated=*old;
                validated.cham_ready=0;
                cache_cham_rig(&validated,old);
                if (validated.cham_ready) {
                    memcpy(stage[j].cham_idx,validated.cham_idx,sizeof(validated.cham_idx));
                    memcpy(stage[j].cham_native,validated.cham_native,sizeof(validated.cham_native));
                    stage[j].mesh_first=validated.mesh_first; stage[j].mesh_span=validated.mesh_span;
                    stage[j].cham_ready=1;
                }
            }
            break;
        }
    }
}

static int probe_battle_class(uint64_t klass) {
    static uint8_t buf[0x10000];
    for (int r = 0; r < g_nregions; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != klass) continue;
                uint64_t obj = a + i;
                if (dict_looks_valid(rr_u64(obj + RR_OFF_BATTLE_MODELS))) return 1;
                uint64_t w = rr_u64(obj + RR_OFF_BATTLE_WORLD);
                if (PL(w) && dict_looks_valid(rr_u64(w + RR_OFF_WEM_BATTLE_CHARS))) return 1;
            }
        }
    }
    return 0;
}

static uint64_t resolve_battle_class(void) {
    collect_hits("BattleEntitiesModel");
    if (!g_nhits) return 0;
    collect_candidates("BattleEntitiesModel");
    for (int i = 0; i < g_ncands; i++)
        if (probe_battle_class(g_cands[i])) return g_cands[i];
    return 0;
}

static uint64_t find_battle_instance(void) {
    if (!g_k_battle) return 0;
    uint64_t best = 0;
    LONG best_n = -1;
    static uint8_t buf[0x10000];
    for (int r = 0; r < g_nregions; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != g_k_battle) continue;
                uint64_t b = a + i;
                uint64_t dict = rr_u64(b + RR_OFF_BATTLE_MODELS);
                if (!dict_looks_valid(dict)) continue;
                LONG n = rr_i32(dict + 0x20);
                if (n > best_n) { best_n = n; best = b; }
            }
        }
    }
    return best;
}

/* Fill from BattleEntitiesModel._models (+0x50). */
static int cache_from_battle(void) {
    if (!PL(g_battle)) return 0;
    uint64_t dict = rr_u64(g_battle + RR_OFF_BATTLE_MODELS);
    int n = 0, stride = 0;
    uint64_t entries = 0;
    if (!u_dict(dict, &n, &entries, &stride)) return 0;
    if (n <= 0 || n > 4096 || stride < 0x18) return 0;

    static uint8_t buf[0x10000];
    size_t bytes = (size_t)n * (size_t)stride;
    if (bytes > sizeof(buf)) bytes = sizeof(buf);
    int per = (int)(bytes / (size_t)stride);
    if (per <= 0) return 0;
    if (!rr_read(entries, buf, bytes)) return 0;

    int count = 0;
    for (int i = 0; i < per && count < RR_MAX_PLAYERS; i++) {
        uint64_t obj = 0;
        memcpy(&obj, buf + (size_t)i * (size_t)stride + 0x10, 8);
        if (!PL(obj)) continue;
        if (rr_u64(obj) != g_k_char) continue;      /* only characters */
        ENT_CACHE tmp;
        fill_entry(&tmp, obj);
        if (!tmp.obj) continue;
        g_stage[count++] = tmp;
    }
    if (count == 0) return 0;

    cache_roster_identity(g_stage, count);
    cache_mesh_views(g_stage, count);
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    memcpy(g_cache, g_stage, sizeof(ENT_CACHE) * (size_t)count);
    g_ncache = count;
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    g_anchor = g_cache[0].obj;
    return count;
}

static int cache_from_world(void) {
    if (!PL(g_world) || !g_k_world) return -1;
    uint64_t klass = 0, dict = 0;
    if (!rr_read(g_world, &klass, sizeof(klass))) return -2;
    if (klass != g_k_world) return -1;
    if (!rr_read(g_world + RR_OFF_WEM_BATTLE_CHARS, &dict, sizeof(dict))) return -2;
    /* The game can tear down a world without recycling its class word. A
     * successfully read null roster is not a transient read failure. */
    if (!PL(dict)) return -1;
    uint64_t dict_class = 0;
    if (!rr_read(dict, &dict_class, sizeof(dict_class))) return -2;
    if (!PL(dict_class)) return -1;
    char dict_name[64];
    if (!u_class_name(dict_class, dict_name, sizeof(dict_name))) return -2;
    if (!strstr(dict_name, "Dictionary")) return -1;
    int used = 0;
    if (!rr_read(dict + U_DICT_COUNT, &used, sizeof(used)) || used < 0 || used > 4096) return -2;
    if (used == 0) {
        if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
        g_ncache = 0;
        if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
        return 0;
    }
    int n = 0, stride = 0;
    uint64_t entries = 0;
    if (!u_dict(dict, &n, &entries, &stride)) return -2;
    if (n <= 0 || n > 4096 || stride < 0x18) return -2;

    static uint8_t buf[0x10000];
    size_t bytes = (size_t)n * (size_t)stride;
    if (bytes > sizeof(buf)) bytes = sizeof(buf);
    int per = (int)(bytes / (size_t)stride);
    if (per <= 0) return -2;
    if (!rr_read(entries, buf, bytes)) return -2;

    int count = 0;
    for (int i = 0; i < per && count < RR_MAX_PLAYERS; i++) {
        uint64_t obj = 0;
        memcpy(&obj, buf + (size_t)i * (size_t)stride + 0x10, 8);
        if (!PL(obj)) continue;
        ENT_CACHE tmp;
        fill_entry(&tmp, obj);
        if (!tmp.obj) continue;
        g_stage[count++] = tmp;
    }

    cache_roster_identity(g_stage, count);
    cache_mesh_views(g_stage, count);
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    memcpy(g_cache, g_stage, sizeof(ENT_CACHE) * (size_t)count);
    g_ncache = count;
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    if (count) g_anchor = g_cache[0].obj;
    return count;
}

/* Read world collections independently. Each position is validated against its
 * managed type so a stale world cannot turn arbitrary memory into a marker. */
static void cache_security_cameras(void) {
    static RR_SECURITY_CAMERA staged[RR_MAX_SECURITY_CAMERAS];
    uint64_t world=g_world;uint32_t pid=g_rr_pid;RR_CAMERA view={0};
    if(!PL(world)||rr_u64(world)!=g_k_world||!read_camera(&view)||!view.valid)return;
    int count=rr_security_cameras_read(world,view.pos,staged,RR_MAX_SECURITY_CAMERAS);
    if(count<0||world!=g_world||pid!=g_rr_pid||rr_u64(world)!=g_k_world)return;
    if(g_cs_ready)EnterCriticalSection(&g_cache_cs);
    memcpy(g_security_cameras,staged,(size_t)count*sizeof(staged[0]));
    g_nsecurity_cameras=count;g_security_world=world;g_security_pid=pid;g_security_stamp=GetTickCount();
    if(g_cs_ready)LeaveCriticalSection(&g_cache_cs);
}

int game_security_cameras(RR_SECURITY_CAMERA* out,int capacity){
    if(!out||capacity<1||!g_cs_ready||!br_get()->camera_esp)return 0;
    int count=0;EnterCriticalSection(&g_cache_cs);
    if(g_security_world==g_world&&g_security_pid==g_rr_pid&&g_security_stamp&&
       GetTickCount()-g_security_stamp<2500){
        count=g_nsecurity_cameras;if(count>capacity)count=capacity;
        memcpy(out,g_security_cameras,(size_t)count*sizeof(out[0]));
    }
    LeaveCriticalSection(&g_cache_cs);return count;
}

static void cache_alarm_boxes(void){
    static RR_ALARM_BOX staged[RR_MAX_ALARM_BOXES];
    uint64_t world=g_world;uint32_t pid=g_rr_pid;RR_CAMERA view={0};
    if(!PL(world)||rr_u64(world)!=g_k_world||!read_camera(&view)||!view.valid)return;
    int count=rr_alarm_boxes_read(world,view.pos,staged,RR_MAX_ALARM_BOXES);
    if(count<0||world!=g_world||pid!=g_rr_pid||rr_u64(world)!=g_k_world)return;
    if(g_cs_ready)EnterCriticalSection(&g_cache_cs);
    memcpy(g_alarm_boxes,staged,(size_t)count*sizeof(staged[0]));
    g_nalarm_boxes=count;g_alarm_world=world;g_alarm_pid=pid;g_alarm_stamp=GetTickCount();
    if(g_cs_ready)LeaveCriticalSection(&g_cache_cs);
}

int game_alarm_boxes(RR_ALARM_BOX* out,int capacity){
    if(!out||capacity<1||!g_cs_ready||!br_get()->alarm_esp)return 0;
    int count=0;EnterCriticalSection(&g_cache_cs);
    if(g_alarm_world==g_world&&g_alarm_pid==g_rr_pid&&g_alarm_stamp&&GetTickCount()-g_alarm_stamp<2500){
        count=g_nalarm_boxes;if(count>capacity)count=capacity;
        memcpy(out,g_alarm_boxes,(size_t)count*sizeof(out[0]));
    }
    LeaveCriticalSection(&g_cache_cs);return count;
}

#include "rr_world_geometry.h"
#include "rr_world_view_bindings.h"
static uint64_t rr_item_view_go(int kind,int id){
    uint64_t updater=g_views_updater;if(!views_updater_valid(updater,g_battle))return 0;
    uint64_t loc=rr_u64(updater+0xE0);if(!u_is(loc,"LocationScreenViewModel"))return 0;
    unsigned off=kind==0?RR_OFF_LOCATION_CARGO_VIEWS:kind==1?RR_OFF_LOCATION_LOOT_VIEWS:RR_OFF_LOCATION_NODE_VIEWS;uint64_t dict=rr_u64(loc+off);RR_CB_DICT state;if(!rr_cb_dict(dict,&state)||state.count>4096)return 0;
    typedef struct {int id;uint64_t view;} BINDING;
    static struct {uint64_t dict;int version,count;BINDING rows[4096];} cache[3];
    static uint64_t cached_location,cached_world;static uint32_t cached_pid;static LONG cached_generation;
    if(cached_location!=loc||cached_world!=g_world||cached_pid!=g_rr_pid||cached_generation!=g_scene_generation){for(int i=0;i<3;++i)cache[i].dict=0;for(int i=0;i<4;++i)wm_trees[i].at=0;cached_location=loc;cached_world=g_world;cached_pid=g_rr_pid;cached_generation=g_scene_generation;}
    if(cache[kind].dict!=dict||cache[kind].version!=state.version){
        int count=0;for(int start=0;start<state.count;start+=128){unsigned char rows[128*24];int n=state.count-start;if(n>128)n=128;
            if(!rr_read(state.entries+0x20+(uint64_t)start*24,rows,(size_t)n*24))return 0;
            for(int i=0;i<n;++i){int next,key;uint64_t view;memcpy(&next,rows+i*24+4,4);memcpy(&key,rows+i*24+8,4);memcpy(&view,rows+i*24+16,8);if(next>=-1&&key>=0&&PL(view))cache[kind].rows[count++]=(BINDING){key,view};}
        }if(!rr_cb_same(&state))return 0;cache[kind].dict=dict;cache[kind].version=state.version;cache[kind].count=count;
    }
    for(int i=0;i<cache[kind].count;++i)if(cache[kind].rows[i].id==id){uint64_t view=cache[kind].rows[i].view;
        if(kind==0){if(!u_is(view,"LocationCargoView")||rr_i32(view+0x10)!=id)return 0;view=rr_u64(view+0x20);}
        if(!u_is(view,kind==0?"CargoView":kind==1?"LootObjectView":"LootNodeView"))return 0;
        uint64_t native=rr_u64(view+0x10);return PL(native)?rr_u64(native+0x20):0;
    }return 0;
}
static void rr_item_shape(RR_CARGO_BAG* marker){
    if(!br_get()->cargo_boxes&&!br_get()->cargo_chams)return;
    uint64_t go=marker->kind==RR_WORLD_CARGO?(marker->source?rr_item_view_go(0,marker->id):0):rr_item_view_go(marker->source==1?1:2,marker->id);
    if(!go&&marker->kind==RR_WORLD_CARGO)go=rr_wm_dynamic_cargo(marker->id,marker->source);
    if(go)rr_world_geometry_capture(go,marker->pos,&marker->shape);
}
static void cache_cargo_bags(void){
    static RR_CARGO_BAG staged[RR_MAX_CARGO_BAGS];static DWORD last;
    RR_CARGO_TYPE types[128];int ntypes=0;
    uint64_t world=g_world;uint32_t pid=g_rr_pid;LONG generation=g_scene_generation;DWORD now=GetTickCount();
    if(world==g_cargo_world&&pid==g_cargo_pid&&now-last<500)return;last=now;
    RR_CAMERA view={0};if(!PL(world)||rr_u64(world)!=g_k_world||!read_camera(&view)||!view.valid)return;
    BR_Config* cfg=br_get();int count=0;
    for(int kind=RR_WORLD_CARGO;kind<=RR_WORLD_BAG;++kind){
        if(!(kind==RR_WORLD_CARGO?cfg->cargo_esp:cfg->show_dropped_loot))continue;
        int got=rr_cb_read_filtered(world,kind,view.pos,staged+count,RR_MAX_CARGO_BAGS/2,cfg,
            kind==RR_WORLD_CARGO?types:NULL,kind==RR_WORLD_CARGO?&ntypes:NULL);
        if(got>0)count+=got;
    }
    for(int i=0;i<count;++i)if(staged[i].kind==RR_WORLD_CARGO){RR_V3 d={staged[i].pos.x-view.pos.x,staged[i].pos.y-view.pos.y,staged[i].pos.z-view.pos.z};if(d.x*d.x+d.y*d.y+d.z*d.z<=cfg->cargo_distance*cfg->cargo_distance)rr_item_shape(staged+i);}
    if(g_cs_ready)EnterCriticalSection(&g_cache_cs);
    if(world==g_world&&pid==g_rr_pid&&generation==g_scene_generation){
        if(g_cargo_world!=world||g_cargo_pid!=pid)g_ncargo_types=0;
        for(int i=0;i<ntypes;++i){int found=0;for(int j=0;j<g_ncargo_types;++j)if(g_cargo_types[j].key==types[i].key)found=1;
            if(!found&&g_ncargo_types<128)g_cargo_types[g_ncargo_types++]=types[i];}
        memcpy(g_cargo_bags,staged,(size_t)count*sizeof(staged[0]));
        g_ncargo_bags=count;g_cargo_world=world;g_cargo_pid=pid;g_cargo_stamp=GetTickCount();
    }
    if(g_cs_ready)LeaveCriticalSection(&g_cache_cs);
}

int game_cargo_bags(RR_CARGO_BAG* out,int capacity){
    BR_Config* cfg=br_get();if(!out||capacity<1||!g_cs_ready||(!cfg->cargo_esp&&!cfg->show_dropped_loot))return 0;
    int count=0;EnterCriticalSection(&g_cache_cs);
    if(g_cargo_world==g_world&&g_cargo_pid==g_rr_pid&&g_cargo_stamp&&GetTickCount()-g_cargo_stamp<1500)
        for(int i=0;i<g_ncargo_bags&&count<capacity;++i){
            const RR_CARGO_BAG* marker=g_cargo_bags+i;
            if((marker->kind==RR_WORLD_CARGO&&cfg->cargo_esp&&rr_cargo_matches(cfg,marker->rarity,marker->type_key))||
               (marker->kind==RR_WORLD_BAG&&cfg->show_dropped_loot))out[count++]=*marker;
        }
    LeaveCriticalSection(&g_cache_cs);return count;
}

int game_cargo_types(RR_CARGO_TYPE* out,int capacity){
    if(!out||capacity<1||!g_cs_ready)return 0;int count=0;EnterCriticalSection(&g_cache_cs);
    if(g_cargo_world==g_world&&g_cargo_pid==g_rr_pid){count=g_ncargo_types;if(count>capacity)count=capacity;memcpy(out,g_cargo_types,(size_t)count*sizeof(*out));}
    LeaveCriticalSection(&g_cache_cs);return count;
}

static void cache_world_markers(void) {
    static const struct { unsigned dict_off, pos_off; int kind; const char *klass, *name; } sources[] = {
        {RR_OFF_WEM_CONTAINERS, RR_OFF_CONTAINER_POS, 3, "ContainerModel", "Container"},
        {RR_OFF_WEM_DOORS, RR_OFF_DOOR_POS, 4, "DoorModel", "Door"},
        {RR_OFF_WEM_VEHICLE_LOOT, RR_OFF_VEHICLE_LOOT_POS, 6, "VehicleLootModel", "Vehicle loot"}
    };
    LOOT_CACHE staged[RR_MAX_WORLD_MARKERS];
    float distance2[RR_MAX_WORLD_MARKERS]; RR_V3 origin = {0, 0, 0};
    int total = 0; uint64_t world = g_world;
    if (!PL(world) || rr_u64(world) != g_k_world) return;
    uint64_t camera = g_cam_obj;
    int have_origin = camera_validate(camera) && rr_read(camera + RR_OFF_CAM_POS, &origin, sizeof origin) &&
        isfinite(origin.x) && isfinite(origin.y) && isfinite(origin.z);
    for (int s = 0; s < sizeof(sources)/sizeof(sources[0]); ++s) {
        BR_Config* cfg = br_get();
        int enabled = s == 0 ? cfg->show_containers : s == 1 ? cfg->show_doors : cfg->show_vehicle_loot;
        if (!enabled) continue;
        uint64_t dict = rr_u64(world + sources[s].dict_off), entries = 0;
        int n = 0, stride = 0;
        if (!u_dict(dict, &n, &entries, &stride) || n < 0 || n > 4096 || stride != 0x18) continue;
        int category_start = total;
        for (int i = 0; i < n; ++i) {
            uint8_t row[0x18]; uint64_t obj; int32_t id;
            if (!rr_read(entries + (uint64_t)i * 0x18, row, sizeof row)) break;
            memcpy(&id, row + 8, 4); memcpy(&obj, row + 0x10, 8);
            if (!u_is(obj, sources[s].klass)) continue;
            uint64_t pos = rr_u64(obj + sources[s].pos_off);
            unsigned position_offset;
            if (u_is(pos, "PositionModel")) position_offset = RR_OFF_POS_X;
            else if (u_is(pos, "InteractPositionModel")) position_offset = RR_OFF_INTERACT_POS_X;
            else continue;
            RR_V3 v;
            if (!rr_read(pos + position_offset, &v, sizeof v) || !isfinite(v.x) || !isfinite(v.y) || !isfinite(v.z) ||
                fabsf(v.x) > 500000 || fabsf(v.y) > 500000 || fabsf(v.z) > 500000) continue;
            float dx = v.x - origin.x, dy = v.y - origin.y, dz = v.z - origin.z;
            float score = dx * dx + dy * dy + dz * dz;
            int at = rr_world_marker_reserve(distance2, category_start, &total,
                                             RR_MAX_WORLD_MARKERS / 4, score, have_origin);
            if (at < 0) continue;
            LOOT_CACHE* m = &staged[at]; memset(m, 0, sizeof *m);
            m->id = id; m->kind = sources[s].kind; m->pos = v; m->obj = obj;
            snprintf(m->name, sizeof m->name, "%s", sources[s].name);
            if (sources[s].kind == 4) {
                uint64_t state = rr_u64(obj + RR_OFF_DOOR_STATE);
                uint64_t data = u_is(state, "DoorStateModel") ? rr_u64(state + RR_OFF_DOOR_STATE_DATA) : 0;
                uint64_t value = u_is(data, "ReferenceData`1") ? rr_u64(data + RR_OFF_PRIM_VALUE) : 0;
                char name[24] = {0};
                if (u_is(value, "DoorStateDescription") && u_string(rr_u64(value + 0x10), name, sizeof name))
                    snprintf(m->name, sizeof m->name, "Door: %s", name);
            }
        }
    }
    if (world != g_world || rr_u64(world) != g_k_world) return;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    memcpy(g_world_markers, staged, sizeof(staged[0]) * (size_t)total);
    g_nworld_markers = total; g_markers_world = world; g_markers_stamp = GetTickCount();
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
}

/* World membership defines hiding-object coverage. Cosmetic type delegates
 * and compiler-generated closure names must not exclude boxes or toilets. */
static void cache_hide_objects(void) {
    uint64_t world = g_world;
    static RR_HIDE_SNAPSHOT staged;
    if (!PL(world) || rr_u64(world) != g_k_world) return;
    if(!rr_hide_read(g_battle_model,world,&staged))memset(&staged,0,sizeof(staged));
    if (world != g_world || rr_u64(world) != g_k_world) return;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    g_hide_snapshot=staged;
    memcpy(g_hide_objects,staged.objects,sizeof(staged.objects[0])*(size_t)staged.nobjects);
    g_nhide_objects=staged.nobjects;g_hide_world=world;g_hide_stamp=GetTickCount();
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
}

static uint64_t loot_delegate_value(uint64_t func, int direct_offset, const char* closure) {
    if (!u_is(func,"Func`1")) return 0;
    uint64_t target=rr_u64(func+0x20);
    if (closure && u_is(target,closure)) return rr_u64(target+(uint64_t)direct_offset);
    if (!u_is(target,"<>c__DisplayClass5_0`1")) return 0;
    uint64_t en=rr_u64(target+0x10); int index=rr_i32(target+0x18);
    if (!u_is(en,"Enum`1")) return 0;
    uint64_t list=rr_u64(en+0x10);
    if (!u_is(list,"List`1")) return 0;
    int count=rr_i32(list+0x18); uint64_t array=rr_u64(list+0x10);
    if (!PL(array) || count<0 || count>100000 || index<0 || index>=count ||
        rr_u64(array+0x18)<(uint64_t)count) return 0;
    return rr_u64(array+0x20+(uint64_t)index*8);
}

/* Runs on the discovery worker. A slot is published only after its world,
 * state, description, position and item have all been validated. */
/* Track rejection reasons per loot kind. An invalid chain must remain
 * distinguishable from a successfully read empty/taken flag.
 */
enum {
    LST_SEEN = 0,   /* dictionary entries                                  */
    LST_CLASS,      /* obj is not the expected node class                  */
    LST_DESC,       /* description class wrong, or its key does not match  */
    LST_POS,        /* position unreadable or not finite                   */
    LST_EMPTY,      /* node is already empty/taken - the normal skip        */
    LST_FLAG,       /* the empty/taken flag itself is unreadable            */
    LST_LOOT,       /* loot description class wrong                        */
    LST_INV,        /* item description class wrong                        */
    LST_RARITY,     /* rarity outside 1..6                                 */
    LST_NAME,       /* item name unreadable                                */
    LST_N
};
static int g_loot_stat[2][LST_N];

static void cache_loot(int kind) {
    uint64_t world=g_world;
    uint32_t pid=g_rr_pid;LONG generation=g_scene_generation;BR_Config* cfg=br_get();RR_CAMERA camera={0};int selected_count=0;
    RR_CARGO_BAG selected[128];float selected_distance[128];int have_origin=cfg->cargo_esp&&read_camera(&camera)&&camera.valid;
    int st[LST_N];
    if (!PL(world) || rr_u64(world)!=g_k_world) return;
    LOOT_CACHE staged[RR_MAX_LOOT];
    int total=0;
    uint64_t dict=rr_u64(world+(kind==1?0xA0:0xB0)), entries=0;
    int used=0,n=0,stride=0;
    memset(st,0,sizeof st);
    if (!rr_ok() || (dict && (!PL(dict) || !rr_read(dict+U_DICT_COUNT,&used,4) || used<0 || used>4096))) return;
    if (used && (!u_dict(dict,&n,&entries,&stride) || n!=used || stride!=0x18)) return;
    for (int i=0;i<n;++i) {
        uint8_t entry[0x18]; int32_t key; uint64_t obj;
        if (!rr_read(entries+(uint64_t)i*0x18,entry,sizeof(entry))) return;
        int32_t next;memcpy(&next,entry+4,4);if(next < -1)continue;
        st[LST_SEEN]++;
        memcpy(&key,entry+8,4); memcpy(&obj,entry+0x10,8);
        if (!u_is(obj,kind==1?"RandomLootObjectModel":"LootNodeModel")) { st[LST_CLASS]++; continue; }
        uint64_t desc=rr_u64(obj+(kind==1?0x20:0x10)), inventory=0, lootobj=0;
        if (!u_is(desc,kind==1?"RandomLootObjectDescription":"LocationLootNodeDescription") ||
            rr_i32(desc+0x20)!=key) { st[LST_DESC]++; continue; }
        RR_V3 pos;
        uint64_t pos_addr = desc + (kind==1?0x24:0x38);
        if (!rr_read(pos_addr,&pos,sizeof(pos)) ||
            !isfinite(pos.x) || !isfinite(pos.y) || !isfinite(pos.z) ||
            fabsf(pos.x)>500000 || fabsf(pos.y)>500000 || fabsf(pos.z)>500000) { st[LST_POS]++; continue; }
        uint64_t flag_addr = 0;
        if (kind==1) {
            uint64_t state=rr_u64(obj+0x10),ref=rr_u64(obj+0x18); uint8_t taken=255;
            if (!u_is(state,"BoolData") || !rr_read(state+0x18,&taken,1)) { st[LST_FLAG]++; continue; }
            if (taken!=0) { st[LST_EMPTY]++; continue; }
            if (!u_is(ref,"ReferenceData`1")) { st[LST_FLAG]++; continue; }
            flag_addr = state + 0x18;
            uint64_t item=rr_u64(ref+0x18);
            if (!u_is(item,"LootObjectItemDescription")) { st[LST_LOOT]++; continue; }
            lootobj=item;
            inventory=loot_delegate_value(rr_u64(item+0x20),0,NULL);
        } else {
            uint64_t emptyflag=rr_u64(obj+0x30),data=PL(emptyflag)?rr_u64(emptyflag+0x10):0;
            uint8_t value=255;
            if (!u_is(emptyflag,"PrimitiveModel`1") || !u_is(data,"BoolData") ||
                !rr_read(data+0x18,&value,1)) { st[LST_FLAG]++; continue; }
            if (value!=0) { st[LST_EMPTY]++; continue; }
            flag_addr = data + 0x18;
            uint64_t loot=loot_delegate_value(rr_u64(desc+0x30),0x18,"<>c__DisplayClass46_0");
            if (!u_is(loot,"LootNodeLootDescription")) { st[LST_LOOT]++; continue; }
            lootobj=loot;
            inventory=loot_delegate_value(rr_u64(loot+0x30),0x10,"<>c__DisplayClass3_0");
        }
        if (!u_is(inventory,"InventoryItemDescription")) { st[LST_INV]++; continue; }
        int rarity=rr_i32(inventory+0x30);
        if (!rr_ok() || rarity<0 || rarity>6) { st[LST_RARITY]++; continue; }
        LOOT_CACHE item={0};LOOT_CACHE *l=&item;char raw_id[128];
        if (!u_string(rr_u64(inventory+0x10),raw_id,sizeof(raw_id))) { st[LST_NAME]++; continue; }
        snprintf(l->name,sizeof(l->name),"%s",raw_id);
        l->id=key; l->kind=kind; l->rarity=rarity; l->pos=pos;
        l->obj=obj; l->pos_addr=pos_addr; l->flag_addr=flag_addr;
        l->desc=desc; l->loot=lootobj; l->inv=inventory;
        int type_key=rr_cargo_type_key(raw_id);
        item.type_key=type_key;if(total<RR_MAX_LOOT)staged[total++]=item;
        if(have_origin&&rr_item_matches(cfg,rarity,type_key)){
            RR_V3 d={pos.x-camera.pos.x,pos.y-camera.pos.y,pos.z-camera.pos.z};float score=d.x*d.x+d.y*d.y+d.z*d.z;
            if(isfinite(score)&&score<=cfg->cargo_distance*cfg->cargo_distance){int at=selected_count;
                if(at==128){at=0;for(int k=1;k<128;++k)if(selected_distance[k]>selected_distance[at])at=k;if(score>=selected_distance[at])continue;}else ++selected_count;
                RR_CARGO_BAG* marker=selected+at;memset(marker,0,sizeof(*marker));marker->id=key;marker->kind=RR_WORLD_ITEM;marker->source=kind;marker->pos=pos;marker->rarity=rarity;marker->type_key=type_key;snprintf(marker->name,sizeof(marker->name),"%s",raw_id);selected_distance[at]=score;
            }
        }
    }
    if (world!=g_world || pid!=g_rr_pid || generation!=g_scene_generation || rr_u64(world)!=g_k_world) return;
    for(int i=0;i<selected_count;++i)rr_item_shape(selected+i);
    if(world!=g_world||pid!=g_rr_pid||generation!=g_scene_generation)return;
    int slot=kind-1;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    memcpy(g_loot[slot],staged,sizeof(LOOT_CACHE)*(size_t)total);
    g_nloot[slot]=total; g_loot_world[slot]=world; g_loot_stamp[slot]=GetTickCount();
    memcpy(g_item_markers[slot],selected,(size_t)selected_count*sizeof(selected[0]));g_nitem_markers[slot]=selected_count;
    memcpy(g_loot_stat[slot],st,sizeof st);
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
}

int game_item_markers(RR_CARGO_BAG* out,int capacity){
    if(!out||capacity<1||!g_cs_ready||!br_get()->cargo_esp)return 0;int count=0;DWORD now=GetTickCount();EnterCriticalSection(&g_cache_cs);
    for(int slot=0;slot<2;++slot)if(g_loot_world[slot]==g_world&&g_loot_stamp[slot]&&now-g_loot_stamp[slot]<1500)
        for(int i=0;i<g_nitem_markers[slot]&&count<capacity;++i)if(rr_item_matches(br_get(),g_item_markers[slot][i].rarity,g_item_markers[slot][i].type_key))out[count++]=g_item_markers[slot][i];
    LeaveCriticalSection(&g_cache_cs);return count;
}

/* Loot vacuum. */

/* Writes to loot state, from the addresses cache_loot already validated.
 *
 *   mode 0 "move"  - write the local player's position over each loot
 *                    position, so proximity pickup sees the item there
 *   mode 1 "taken" - set the taken (loose loot) / empty (node) flag
 *
 * apply == 0 resolves and counts only: that is how to see what would be
 * touched before anything changes.
 *
 * Every entry is re-validated immediately before its write - the model still
 * has the expected class name, and its flag is still 0 - so a cache entry that
 * aged out is skipped instead of writing through a stale address. Writes are
 * capped per call for the same reason.
 *
 * Not re-entrant: one caller at a time (the diagnostic mode or the overlay's
 * worker), which is why the staging buffer below can be static.
 */
int rr_loot_vacuum(int mode, int apply, RR_V3* local_pos_out,
                   int* out_ok, int* out_skipped) {
    static LOOT_CACHE items[RR_MAX_LOOT];
    RR_V3 local_pos;
    int have_local = 0, ok = 0, skipped = 0;
    enum { MAX_WRITES = 64 };

    if (out_ok) *out_ok = 0;
    if (out_skipped) *out_skipped = 0;
    memset(&local_pos, 0, sizeof(local_pos));
    if (local_pos_out) memset(local_pos_out, 0, sizeof(*local_pos_out));
    if (!g_cs_ready) return 0;

    /* The local player's transform is the destination for mode 0. */
    for (int i = 0; i < g_ncache; ++i) {
        RR_V3 p;

        if (!g_cache[i].local || !PL(g_cache[i].tr)) continue;
        if (!rr_read(g_cache[i].tr + RR_OFF_CTM_X, &p, sizeof(p))) continue;
        if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z)) continue;
        local_pos = p;
        have_local = 1;
        break;
    }
    if (local_pos_out && have_local) memcpy(local_pos_out, &local_pos, sizeof(local_pos));
    if (mode == 0 && !have_local) return 0;

    for (int kind = 0; kind < 2; ++kind) {
        const char* want = kind == 1 ? "RandomLootObjectModel" : "LootNodeModel";
        int n;

        /* Copy under the lock; the writes below are IOCTLs and must not hold it. */
        EnterCriticalSection(&g_cache_cs);
        n = g_nloot[kind];
        if (n > RR_MAX_LOOT) n = RR_MAX_LOOT;
        memcpy(items, g_loot[kind], sizeof(LOOT_CACHE) * (size_t)n);
        LeaveCriticalSection(&g_cache_cs);

        for (int i = 0; i < n; ++i) {
            const LOOT_CACHE* e = &items[i];
            uint8_t flag = 1;

            if (!PL(e->obj) || !PL(e->flag_addr) || !u_is(e->obj, want)) { skipped++; continue; }
            if (!rr_read(e->flag_addr, &flag, 1) || flag != 0) { skipped++; continue; }

            if (!apply) { ok++; continue; }
            if (ok >= MAX_WRITES) { skipped++; continue; }

            if (mode == 1) {
                uint8_t one = 1;
                if (rr_write(e->flag_addr, &one, 1)) ok++; else skipped++;
            } else {
                if (rr_write(e->pos_addr, &local_pos, sizeof(local_pos))) ok++; else skipped++;
            }
        }
    }

    if (out_ok) *out_ok = ok;
    if (out_skipped) *out_skipped = skipped;
    return ok + skipped;
}

/* Clear addresses and caches tied to the previous process before discovery
 * in a new attachment. Heap addresses from the old process are not reusable
 * even if its replacement has the same executable name.
 */
void game_reattach_reset(void) {
    AcquireSRWLockExclusive(&g_scene_bind_lock);
    InterlockedIncrement(&g_scene_generation);
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    g_ncache = 0;
    g_nvehicles = 0;
    g_nloot[0] = g_nloot[1] = 0;
    g_nitem_markers[0] = g_nitem_markers[1] = 0;
    g_nworld_markers = 0; g_markers_world = 0; g_markers_stamp = 0;
    g_nsecurity_cameras=0;g_security_world=0;g_security_pid=0;g_security_stamp=0;
    g_nalarm_boxes=0;g_alarm_world=0;g_alarm_pid=0;g_alarm_stamp=0;
    g_ncargo_bags=g_ncargo_types=0;g_cargo_world=0;g_cargo_pid=0;g_cargo_stamp=0;
    g_nhide_objects = 0;
    memset(&g_hide_snapshot,0,sizeof(g_hide_snapshot));
    g_hide_world = 0;
    g_hide_stamp = 0;
    g_loot_world[0] = g_loot_world[1] = 0;
    g_loot_stamp[0] = g_loot_stamp[1] = 0;
    g_vehicle_world = 0;
    g_vehicle_generation++;
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    g_world = 0;
    g_cam_obj = 0;
    g_k_world = 0;
    g_k_char = 0;
    g_k_cam = 0;
    g_k_battle = 0;
    g_battle = 0;
    g_battle_model = 0;
    g_views_updater = 0;
    g_aim_updater = 0;
    g_silent_input=g_silent_input_owner=0;
    g_mouse_sensitivity=g_mouse_sensitivity_owner=0;
    g_saved_pid = 0;
    g_saved_world = 0;
    g_nregions = 0;
    g_nheap = 0;
    g_entry_object=0;g_entry_pid=0;g_entry_scan_at=0;
    InterlockedIncrement(&g_scene_generation);
    InterlockedExchange(&g_refresh_requested,1);
    ReleaseSRWLockExclusive(&g_scene_bind_lock);
}

/* Address of the local player's BattleCharacterModel, 0 when the roster is not
 * published yet. Read-only view of the cache under the same lock the scan
 * worker uses. */
uint64_t rr_local_player(void) {
    uint64_t obj = 0;
    int i;
    if (!g_cs_ready) return 0;
    EnterCriticalSection(&g_cache_cs);
    for (i = 0; i < g_ncache; ++i)
        if (g_cache[i].local) { obj = g_cache[i].obj; break; }
    LeaveCriticalSection(&g_cache_cs);
    return obj;
}

int rr_loot_snapshot(RR_LOOT_ENT* out, int max) {    int total = 0, slot;
    if (!out || max <= 0 || !g_cs_ready) return 0;
    for (slot = 0; slot < 2 && total < max; ++slot) {
        int i, n;
        EnterCriticalSection(&g_cache_cs);
        n = g_nloot[slot];
        if (n > RR_MAX_LOOT) n = RR_MAX_LOOT;
        for (i = 0; i < n && total < max; ++i) {
            const LOOT_CACHE* s = &g_loot[slot][i];
            RR_LOOT_ENT* d = &out[total++];
            memset(d, 0, sizeof(*d));
            d->obj = s->obj; d->desc = s->desc;
            d->loot = s->loot; d->inv = s->inv;
            d->pos_addr = s->pos_addr; d->flag_addr = s->flag_addr;
            d->id = s->id; d->kind = s->kind; d->rarity = s->rarity; d->pos = s->pos;
            strncpy(d->name, s->name, sizeof(d->name) - 1);
        }
        LeaveCriticalSection(&g_cache_cs);
    }
    return total;
}

int rr_loot_refresh(RR_LOOT_DEBUG* dbg) {
    uint64_t dict;
    int used;

    if (dbg) {
        memset(dbg, 0, sizeof(*dbg));
        dbg->world = g_world;
        dbg->entries_nodes = -1;
        dbg->entries_loose = -1;
    }
    if (!PL(g_world)) return 0;

    dict = rr_u64(g_world + 0xB0);            /* nodes */
    if (dbg) dbg->dict_nodes = dict;
    if (PL(dict)) {
        used = -1;
        if (rr_read(dict + U_DICT_COUNT, &used, 4) && dbg) dbg->entries_nodes = used;
    }
    dict = rr_u64(g_world + 0xA0);            /* loose loot */
    if (dbg) dbg->dict_loose = dict;
    if (PL(dict)) {
        used = -1;
        if (rr_read(dict + U_DICT_COUNT, &used, 4) && dbg) dbg->entries_loose = used;
    }

    /* Both kinds, because the caller does not know which one it wants and each
     * one writes only its own slot. */
    cache_loot(1);
    cache_loot(2);

    if (dbg) {
        int s;
        for (s = 0; s < 2; ++s) {
            int seen = g_loot_stat[s][LST_SEEN];
            int emp = g_loot_stat[s][LST_EMPTY];
            int bad = seen - g_nloot[s] - emp;
            if (bad < 0) bad = 0;
            if (s == 0) { dbg->loose_seen = seen; dbg->loose_empty = emp; dbg->loose_bad = bad; }
            else        { dbg->nodes_seen = seen; dbg->nodes_empty = emp; dbg->nodes_bad = bad; }
        }
        dbg->cached = g_nloot[0] + g_nloot[1];
    }
    return g_nloot[0] + g_nloot[1];
}

/* Count a vehicle's seat flags only if every entry can be read and validated.
 * A failed read is unknown, not evidence that the vehicle is empty. */
static int vehicle_seat_count(uint64_t seats, int* occupied) {
    if (!PL(seats) || !class_named(rr_u64(seats), "VehicleSeatsModel")) return 0;
    uint64_t map=rr_u64(seats+RR_OFF_SEATS_DATA);
    if (!PL(map) || !class_named(rr_u64(map), "ReferenceMapData`2")) return 0;
    uint64_t list=rr_u64(map+0x18);
    if (!PL(list) || !class_named(rr_u64(list), "List`1")) return 0;
    int n=-1; uint64_t array=rr_u64(list+0x10), length=0;
    if (!rr_read(list+0x18,&n,4) || n<1 || n>32 || !PL(array) ||
        !rr_read(array+0x18,&length,8) || length<(uint64_t)n || length>256) return 0;
    uint64_t items[32];
    if (!rr_read(array+0x20,items,(size_t)n*sizeof(items[0]))) return 0;
    int count=0;
    for (int i=0;i<n;++i) {
        uint64_t seat=items[i];
        if (!PL(seat) || !class_named(rr_u64(seat),"VehicleSeatData")) return 0;
        uint64_t flag=rr_u64(seat+RR_OFF_SEAT_OCCUPIED);
        uint8_t value=255;
        if (!PL(flag) || !class_named(rr_u64(flag),"BoolData") ||
            !rr_read(flag+0x18,&value,1) || value>1) return 0;
        if (value) {
            uint64_t iddata=rr_u64(seat+RR_OFF_SEAT_ENTITY_ID); int32_t id=-1;
            if (!PL(iddata) || !rr_read(iddata+0x18,&id,4) || id<0) return 0;
            ++count;
        }
    }
    *occupied=count; return 1;
}

static void cache_vehicle_render_root(VEH_CACHE* vehicle, uint64_t transform) {
    if (!u_is(transform, "Transform")) return;
    uint64_t native = rr_u64(transform + 0x10);
    uint64_t hierarchy = PL(native) ? rr_u64(native + 0x28) : 0;
    int index = PL(native) ? rr_i32(native + 0x30) : -1;
    int capacity = PL(hierarchy) ? rr_i32(hierarchy + 0x10) : 0;
    if (capacity <= 0 || capacity > 65536 || index < 0 || index >= capacity) return;
    uint64_t arrays[4];
    if (!rr_read(hierarchy + 0x18, arrays, sizeof(arrays)) || !PL(arrays[0]) ||
        !PL(arrays[1]) || !PL(arrays[3]) || rr_u64(arrays[3] + (uint64_t)index * 8) != native) return;
    int depth = 0;
    while (index >= 0 && index < capacity && depth < RR_VEHICLE_POSE_DEPTH) {
        vehicle->render_trs[depth++] = arrays[0] + (uint64_t)index * sizeof(MESH_TRS);
        if (!rr_read(arrays[1] + (uint64_t)index * sizeof(index), &index, sizeof(index))) return;
    }
    if (index == -1) {
        vehicle->render_depth = depth;
        vehicle->render_transform = transform;
        vehicle->render_native = native;
        vehicle->render_hierarchy = hierarchy;
        vehicle->render_index = rr_i32(native + 0x30);
        vehicle->render_view_at = GetTickCount();
    }
}

/* Match model IDs to the vehicle roots used by the rendered scene. */
static void cache_vehicle_views(VEH_CACHE* vehicles, int count) {
    uint64_t updater=g_views_updater, battle=g_battle;
    if (!views_updater_valid(updater,battle) || rr_u64(battle+RR_OFF_BATTLE_WORLD)!=g_world) return;
    for (int kind=0;kind<2;++kind) {
        uint64_t dict=rr_u64(updater+(kind?RR_OFF_VIEWS_HELICOPTERS:RR_OFF_VIEWS_CARS)), entries=0;
        int n=0,stride=0;
        if (!u_dict(dict,&n,&entries,&stride) || n>4096 || stride!=0x18) continue;
        for (int i=0;i<n;++i) {
            uint8_t entry[0x18]; int32_t id; uint64_t view;
            if (!rr_read(entries+(uint64_t)i*0x18,entry,sizeof(entry))) break;
            memcpy(&id,entry+8,4); memcpy(&view,entry+0x10,8);
            if (!PL(view)) continue;
            int j; for (j=0;j<count;++j) if (vehicles[j].kind==kind && vehicles[j].id==id) break;
            if (j==count || !class_named(rr_u64(view),kind?"HelicopterEntityView":"CarEntityView")) continue;
            if (br_get()->vehicle_chams&&!br_get()->cham_native)
                cache_vehicle_render_root(&vehicles[j], rr_u64(view + (kind ? 0x30 : 0x28)));
#ifdef RR_PORT_DIAGNOSTICS
            if (!br_get()->show_vehicles) continue;
            uint64_t ve=rr_u64(view+0x20);
            if (!PL(ve) || !class_named(rr_u64(ve),"VehicleEntityView")) continue;
            uint64_t marker=rr_u64(ve+0x58);
            if (!PL(marker) || !class_named(rr_u64(marker),"VehicleMarkerRootView")) continue;
            uint64_t tr=rr_u64(marker+0x20);
            if (!PL(tr) || !class_named(rr_u64(tr),"Transform")) continue;
            uint64_t native=rr_u64(tr+0x10), h=PL(native)?rr_u64(native+0x28):0;
            int idx=PL(native)?rr_i32(native+0x30):-1;
            int capacity=PL(h)?rr_i32(h+0x10):0;
            uint64_t pointers=PL(h)?rr_u64(h+0x30):0;
            if (capacity<1 || capacity>2048 || idx<0 || idx>=capacity || !PL(pointers) ||
                rr_u64(pointers+(uint64_t)idx*8)!=native) continue;
            vehicles[j].marker_transform=tr; vehicles[j].marker_native=native;
            vehicles[j].marker_h=h; vehicles[j].marker_idx=idx;
#endif
        }
    }
}

/* Authoritative world dictionaries contain only currently replicated cars and
 * helicopters. Validate both dictionary key and object ID before publishing. */
static void vehicle_owner_role(uint64_t object, int kind, char* role, size_t capacity) {
    if (!capacity) return;
    role[0] = 0;
    uint64_t model = rr_u64(object + (kind ? RR_OFF_HELI_OWNER_ROLE : RR_OFF_CAR_OWNER_ROLE));
    if (!u_is(model, "PrimitiveModel`1")) return;
    uint64_t data = rr_u64(model + 0x10);
    if (!u_is(data, "ReferenceData`1")) return;
    uint64_t description = rr_u64(data + RR_OFF_REF_VALUE);
    if (!u_is(description, "PlayerRoleDescription")) return;
    if (!u_string(rr_u64(description + RR_OFF_DESC_NAME), role, capacity)) role[0] = 0;
}

static void cache_vehicles(void) {
    uint64_t world = g_world, klass = 0;
    if (!PL(world) || !rr_read(world, &klass, 8) || klass != g_k_world) return;
    int count = 0;
    for (int kind = 0; kind < 2; ++kind) {
        int begin = count, failed = 0;
        uint64_t dict = rr_u64(world + (kind ? RR_OFF_WEM_HELICOPTERS : RR_OFF_WEM_CARS));
        int used = 0;
        if (!rr_ok() || (dict && (!PL(dict) || !rr_read(dict + U_DICT_COUNT, &used, 4) || used < 0 || used > 4096))) failed = 1;
        int n = 0, stride = 0; uint64_t entries = 0;
        if (!failed && used && (!u_dict(dict, &n, &entries, &stride) || stride != 0x18 || n != used)) failed = 1;
        for (int i = 0; !failed && i < n && count < RR_MAX_VEHICLES; ++i) {
            uint8_t entry[0x18], head[(RR_OFF_CAR_ID > RR_OFF_HELI_ID ? RR_OFF_CAR_ID : RR_OFF_HELI_ID) + 4];
            int32_t key, id; uint64_t obj, k;
            if (!rr_read(entries + (uint64_t)i * 0x18, entry, sizeof(entry))) { failed = 1; break; }
            memcpy(&key, entry + 8, 4); memcpy(&obj, entry + 0x10, 8);
            if (!PL(obj) || !rr_read(obj, head, sizeof(head))) continue;
            memcpy(&k, head, 8); memcpy(&id, head + (kind ? RR_OFF_HELI_ID : RR_OFF_CAR_ID), 4);
            if (id != key || !class_named(k, kind ? "HelicopterModel" : "CarModel")) continue;
            uint64_t tr = rr_u64(obj + (kind ? RR_OFF_HELI_TRANSFORM : RR_OFF_CAR_TRANSFORM));
            if (!PL(tr)) continue;
            VEH_CACHE* v = &g_vehicles_stage[count];
            memset(v, 0, sizeof(*v));
            v->obj = obj; v->klass = k; v->tr = tr; v->id = id; v->kind = kind;
            vehicle_owner_role(obj, kind, v->role, sizeof(v->role));
            int want_seats = br_get()->show_vehicle_markers && br_get()->show_vehicle_occupants;
#ifdef RR_PORT_DIAGNOSTICS
            want_seats |= br_get()->show_vehicles;
#endif
            if (want_seats) {
                uint64_t seats=rr_u64(obj+(kind?RR_OFF_HELI_SEATS:RR_OFF_CAR_SEATS));
                v->occupants_known=vehicle_seat_count(seats,&v->occupants);
            }
            uint64_t desc = rr_u64(obj + (kind ? RR_OFF_HELI_DESC : RR_OFF_CAR_DESC));
            uint64_t name = PL(desc) ? rr_u64(desc + 0x10) : 0;
            if (PL(name)) u_string(name, v->name, sizeof(v->name));
            if (!v->name[0]) snprintf(v->name, sizeof(v->name), "%s", kind ? "HELICOPTER" : "CAR");
            ++count;
        }
        if (failed) {
            count = begin;
            if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
            for (int i = 0; g_vehicle_world == world && i < g_nvehicles && count < RR_MAX_VEHICLES; ++i)
                if (g_vehicles[i].kind == kind) {
                    g_vehicles_stage[count] = g_vehicles[i];
                    g_vehicles_stage[count].occupants_known=0;
                    g_vehicles_stage[count++].occupants=0;
                }
            if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
        }
    }
    if (world != g_world) return;
    for (int i = 0; i < count; ++i) g_vehicles_stage[i].render_depth = 0;
    cache_vehicle_views(g_vehicles_stage,count);
    if (world != g_world) return;
    static VEH_CACHE previous_vehicles[RR_MAX_VEHICLES];
    int previous_count=0;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    if (g_vehicle_world == world) {
        previous_count=g_nvehicles;
        if (previous_count>0) memcpy(previous_vehicles,g_vehicles,
                                     (size_t)previous_count*sizeof(previous_vehicles[0]));
    }
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    /* Keep a recently validated render root through an incomplete view-table
     * refresh. The model, transform, hierarchy and native slot must still
     * match; sampling validates the TRS chain again before it is drawn. */
    for (int i=0; i<count; ++i) {
        VEH_CACHE* v=&g_vehicles_stage[i];
        if (v->render_depth) continue;
        for (int j=0; j<previous_count; ++j) {
            const VEH_CACHE* old=&previous_vehicles[j];
            if (old->obj!=v->obj || old->id!=v->id || old->kind!=v->kind ||
                !old->render_depth || !old->render_view_at ||
                GetTickCount()-old->render_view_at>1500) continue;
            uint64_t h=old->render_hierarchy, native=old->render_native;
            int capacity=PL(h)?rr_i32(h+0x10):0;
            uint64_t slots=PL(h)?rr_u64(h+0x30):0;
            if (old->render_index<0 || old->render_index>=capacity || capacity>65536 ||
                !PL(slots) || rr_u64(old->render_transform+0x10)!=native ||
                rr_u64(native+0x28)!=h || rr_i32(native+0x30)!=old->render_index ||
                rr_u64(slots+(uint64_t)old->render_index*8)!=native) break;
            memcpy(v->render_trs,old->render_trs,sizeof(v->render_trs));
            v->render_depth=old->render_depth;
            v->render_transform=old->render_transform; v->render_native=native;
            v->render_hierarchy=h; v->render_index=old->render_index;
            v->render_view_at=old->render_view_at;
            break;
        }
    }
    if (world != g_world) return;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    memcpy(g_vehicles, g_vehicles_stage, sizeof(VEH_CACHE) * (size_t)count);
    g_nvehicles = count;
    g_vehicle_world = world;
    ++g_vehicle_generation;
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
}

static int camera_basis_valid(const RR_CAMERA* cam);
/* Explicit view matrices are stored; implicit views must be recomputed from
 * the final camera pose, just as Unity's getter does. Never invoke Unity here.
 * Layout is pinned to the actual engine getter bodies in build 26807668. */
static int camera_read_native(uint64_t brain,RR_CAMERA* out){
    uint64_t camera=rr_u64(brain+0x50);
    if(!PL(camera))return 0; /* Output camera not created yet. */
    if(!u_is(camera,"Camera"))return -2;
    static volatile LONG verified_pid;
    static SRWLOCK verification_lock=SRWLOCK_INIT;
    static const unsigned char view_guard[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x80,0xB9,0x02,0x05,0,0,0,0x48,0x8B,0xFA,0x48,0x8B,0xD9,0x74,0x09,0x48,0x8D,0x51,0x70,0xE8,0x0E,0x71,0x2C,0,0x0F,0x10,0x43,0x70};
    static const unsigned char projection_guard[]={0x44,0x0F,0x28,0x44,0x24,0x40,0x48,0x8D,0x83,0xB0,0,0,0,0x0F,0x28,0x7C,0x24,0x50,0x0F,0x28,0x74,0x24,0x60,0x48,0x8B,0xBC,0x24,0x88,0,0,0,0xC6,0x83,0,0x05,0,0,0};
    if((uint32_t)InterlockedCompareExchange(&verified_pid,0,0)!=g_rr_pid){
        AcquireSRWLockExclusive(&verification_lock);
        uint64_t module=0;uint32_t size=0;unsigned char bytes[64];
        if(!rr_module("UnityPlayer.dll",&module,&size)||size<0x33E2A7||
           !rr_read(module+0x76BE0,bytes,sizeof(view_guard))||memcmp(bytes,view_guard,sizeof(view_guard))||
           !rr_read(module+0x33E27B,bytes,sizeof(projection_guard))||memcmp(bytes,projection_guard,sizeof(projection_guard))){ReleaseSRWLockExclusive(&verification_lock);return -3;}
        InterlockedExchange(&verified_pid,(LONG)g_rr_pid);
        ReleaseSRWLockExclusive(&verification_lock);
    }
    uint64_t native=rr_u64(camera+0x10);
    if(!PL(native))return -4;
    for(int attempt=0;attempt<2;++attempt){
        float first[32],second[32];unsigned char flags[3],after[3];
        /* +0x502 selects an implicit view derived from Transform; it is not
           a dirty bit. The engine recomputes that view without clearing it. */
        if(!rr_read(native+0x500,flags,sizeof(flags))||flags[0])continue;
        if(!rr_read(native+0x70,first,sizeof(first))||!rr_read(native+0x70,second,sizeof(second))||
           !rr_read(native+0x500,after,sizeof(after)))return -5;
        if(after[0]||flags[2]!=after[2]||
           (flags[2]?memcmp(first+16,second+16,16*sizeof(float)):memcmp(first,second,sizeof(first))))continue;
        if(rr_u64(brain+0x50)!=camera||rr_u64(camera+0x10)!=native)return -6;
        if(flags[2]){
            RR_CAMERA cached=*out;
            if(rr_camera_native_decode(second,second+16,&cached)){
                float dot=cached.fwd.x*out->fwd.x+cached.fwd.y*out->fwd.y+cached.fwd.z*out->fwd.z;
                if(dot>1)dot=1;if(dot< -1)dot=-1;
                LONG gap=(LONG)(acosf(dot)*57295.779513f),previous=g_camera_cache_gap_max;
                while(gap>previous){LONG seen=InterlockedCompareExchange(&g_camera_cache_gap_max,gap,previous);if(seen==previous)break;previous=seen;}
            }
            rr_camera_pose_view(out,second);
        }
        return rr_camera_native_decode(second,second+16,out)?(flags[2]?2:1):-7;
    }
    return -8;
}
static int camera_read_final(uint64_t model,RR_CAMERA* out) {
    uint64_t world=g_world,battle=g_battle,battle_model=g_battle_model,aim=g_aim_updater;
    uint32_t pid=g_rr_pid;
    LONG generation=InterlockedCompareExchange(&g_scene_generation,0,0);
    if(generation&1)return 0;
    if(!PL(world)||!u_is(battle_model,"BattleModel")||
       !u_is(model,"BattleCameraModel")||
       rr_u64(battle_model+RR_OFF_BATTLE_ENTITIES)!=battle||
       rr_u64(battle_model+RR_OFF_BATTLE_CAMERA)!=model||
       rr_u64(battle+RR_OFF_BATTLE_WORLD)!=world||
       !u_is(aim,"BattleAimTargetUpdater")||rr_u64(aim+RR_OFF_AIM_BATTLE)!=battle)return 0;
    uint64_t brain=rr_u64(aim+RR_OFF_AIM_BRAIN);
    if(!u_is(brain,"CinemachineBrain"))return 0;
    /* Frame ID alone is insufficient: Cinemachine marks it before writing the
     * final state. Compare two complete reads too, then retry once on a boundary. */
    for(int attempt=0;attempt<2;++attempt){
        unsigned char first[RR_CAMERA_STATE_BYTES],second[RR_CAMERA_STATE_BYTES];uint32_t before,after;
        if(!rr_read(brain+RR_OFF_FC_BRAIN_FRAME,&before,4)||
           !rr_read(brain+RR_OFF_CAMERA_BRAIN_STATE,first,sizeof(first))||
           !rr_read(brain+RR_OFF_CAMERA_BRAIN_STATE,second,sizeof(second))||
           !rr_read(brain+RR_OFF_FC_BRAIN_FRAME,&after,4))return 0;
        if(before!=after||memcmp(first,second,sizeof(first)))continue;
        RR_CAMERA next={0};
        if(!rr_camera_state_decode(second,&next)||!camera_basis_valid(&next)||
           model!=g_cam_obj||world!=g_world||battle!=g_battle||battle_model!=g_battle_model||
           aim!=g_aim_updater||pid!=g_rr_pid||rr_u64(aim+RR_OFF_AIM_BRAIN)!=brain||
           generation!=InterlockedCompareExchange(&g_scene_generation,0,0))return 0;
        int native_result=camera_read_native(brain,&next);InterlockedExchange(&g_camera_native_status,native_result);
        if(native_result<0)return 0;
        if(generation!=InterlockedCompareExchange(&g_scene_generation,0,0)||world!=g_world||pid!=g_rr_pid)return 0;
        next.model_source=model;next.frame_id=after;*out=next;return 1;
    }
    return 0;
}

int game_aim_mouse_state(float* degrees_per_count,uint32_t* frame){
    if(!degrees_per_count||!frame)return 0;*degrees_per_count=0;*frame=0;
    uint64_t sensitivity=g_mouse_sensitivity,owner=g_mouse_sensitivity_owner,world=g_world;
    uint64_t aim=g_aim_updater,brain=PL(aim)?rr_u64(aim+RR_OFF_AIM_BRAIN):0;
    float value;uint32_t at;
    if(!g_rr_pid||!PL(world)||owner!=g_battle_model||!u_is(sensitivity,"SensitivityModel")||
       !PL(brain)||!rr_read(brain+RR_OFF_FC_BRAIN_FRAME,&at,4)||
       !rr_read(sensitivity+RR_OFF_AIM_WEAPON_SENSITIVITY,&value,4))return 0;
    /* Installed Battle/Look binding: inverted Y, ScaleVector2(0.0018,0.0018).
     * KeyboardShooterLookInputUpdater multiplies it by current WeaponValue,
     * which already includes the player's normal/ADS sensitivity and weapon.
     * PlayerRotationInputModel.SetRotation accepts RADIANS (ultimately calls
     * Quaternion.Internal_FromEulerRad). Steering expects DEGREES per count;
     * omitting this conversion makes every correction 180/pi times too large. */
    float rate=value*.0018f*57.29577951308232f;
    if(!isfinite(rate)||rate<.00001f||rate>10.f||world!=g_world||owner!=g_battle_model||
       sensitivity!=g_mouse_sensitivity||aim!=g_aim_updater)return 0;
    *degrees_per_count=rate;*frame=at;return 1;
}

int game_silent_source(RR_SILENT_SOURCE* out){
    if(!out)return 0;memset(out,0,sizeof(*out));
    uint64_t world=g_world,model=g_silent_input,owner=g_silent_input_owner,aim=g_aim_updater;
    if(!g_rr_pid||!PL(world)||owner!=g_battle_model||!u_is(owner,"BattleModel")||
       rr_u64(owner+RR_OFF_BATTLE_ENTITIES)!=g_battle||rr_u64(g_battle+RR_OFF_BATTLE_WORLD)!=world||
       !u_is(model,"BattleInputDataModel")||!u_is(aim,"BattleAimTargetUpdater")||
       rr_u64(aim+RR_OFF_AIM_BATTLE)!=g_battle)return 0;
    uint64_t brain=rr_u64(aim+RR_OFF_AIM_BRAIN);uint32_t frame;
    if(!u_is(brain,"CinemachineBrain")||!rr_read(brain+0x78,&frame,4)||world!=g_world||
       owner!=g_battle_model||model!=g_silent_input)return 0;
    *out=(RR_SILENT_SOURCE){g_rr_pid,frame,world,model,u_klass(model),brain+0x78};return 1;
}

/* Walk only the local player's known updater containers, with a strict budget.
 * No roster/heap scan and no weapon-description writes are involved. */
static uint64_t nr_find_updater(uint64_t object,uint64_t recoil,int depth,int* budget){
    if(!PL(object)||depth>10||--*budget<0)return 0;
    if(u_is(object,"SpriteRecoilModelUpdater"))return rr_u64(object+0x30)==recoil?object:0;
    if(u_is(object,"CompositeUpdater")){
        uint64_t list=rr_u64(object+0x10),items=rr_u64(list+0x10);int n=rr_i32(list+0x18);
        if(!PL(items)||n<0||n>256||rr_u64(items+0x18)<(uint64_t)n)return 0;
        for(int i=0;i<n&&*budget>0;++i){uint64_t found=nr_find_updater(rr_u64(items+0x20+i*8),recoil,depth+1,budget);if(found)return found;}
    }else{
        int start=0,end=0;
        if(u_is(object,"PlayerEntityModelUpdater")){start=0x20;end=0x70;}
        else if(u_is(object,"PlayerEntityViewUpdater")){start=0x28;end=0x38;}
        else if(u_is(object,"BattlePlayerUpdater")){start=end=0x68;}
        for(int off=start;off&&off<=end&&*budget>0;off+=8){uint64_t found=nr_find_updater(rr_u64(object+off),recoil,depth+1,budget);if(found)return found;}
    }
    return 0;
}
int game_norecoil_source(RR_NR_SOURCE* out){
    static uint32_t pid;static uint64_t cached;static RR_NR_SOURCE previous;static DWORD checked_at;
    if(!out)return 0;memset(out,0,sizeof(*out));ENTRY_ROOTS roots={0};DWORD now=GetTickCount();
    if(previous.pid==g_rr_pid&&now-checked_at<200&&rr_u64(previous.owner_slot)==previous.recoil&&
       rr_u64(previous.world_slot)==previous.world&&rr_u64(previous.recoil)==previous.recoil_class&&
       rr_read(previous.frame_pointer,&previous.frame,4)){*out=previous;return 1;}
    memset(&previous,0,sizeof(previous));
    if(!entry_roots(&roots)||!u_is(roots.battle_model,"BattleModel")||!u_is(roots.battle,"BattleEntitiesModel")||
       !u_is(roots.world,"WorldEntitiesModel")||!u_is(roots.updater,"BattleUpdater")||
       rr_u64(roots.updater+0xe0)!=roots.battle_model||rr_u64(roots.battle+0x60)!=roots.world)return 0;
    uint64_t player=rr_u64(roots.battle+0xd0),client=rr_u64(player+0x18),recoil=rr_u64(client+0x2b8);
    uint64_t brain=rr_u64(roots.aim+0x48);uint32_t frame=0;
    if(!u_is(player,"PlayerEntityModel")||!u_is(client,"PlayerClientModel")||!u_is(recoil,"RecoilModel")||
       !u_is(brain,"CinemachineBrain")||!rr_read(brain+0x78,&frame,4))return 0;
    if(pid!=g_rr_pid||!u_is(cached,"SpriteRecoilModelUpdater")||rr_u64(cached+0x30)!=recoil){
        cached=0;pid=g_rr_pid;int id=rr_i32(player+0x10),budget=1024;
        for(int d=0;d<2&&!cached;++d){
            uint64_t dict=rr_u64(roots.updater+(d?0xc8:0xc0)),entries=0;int n=0,stride=0;
            if(!u_dict(dict,&n,&entries,&stride)||n<0||n>4096||stride!=0x18)continue;
            for(int i=0;i<n&&!cached;++i){uint64_t entry=entries+(uint64_t)i*stride;
                if(rr_i32(entry)>=0&&rr_i32(entry+8)==id)cached=nr_find_updater(rr_u64(entry+0x10),recoil,0,&budget);}
        }
        if(!cached)cached=nr_find_updater(rr_u64(roots.updater+0x110),recoil,0,&budget);
    }
    if(!cached||rr_u64(client+0x2b8)!=recoil||rr_u64(roots.battle+0xd0)!=player)return 0;
    *out=(RR_NR_SOURCE){g_rr_pid,frame,cached,u_klass(cached),recoil,u_klass(recoil),brain+0x78,client+0x2b8,roots.battle+0x60,roots.world};previous=*out;checked_at=now;return 1;
}

static int camera_basis_valid(const RR_CAMERA* cam){
    float fl=cam->fwd.x*cam->fwd.x+cam->fwd.y*cam->fwd.y+cam->fwd.z*cam->fwd.z;
    float rl=cam->right.x*cam->right.x+cam->right.y*cam->right.y+cam->right.z*cam->right.z;
    float ul=cam->up.x*cam->up.x+cam->up.y*cam->up.y+cam->up.z*cam->up.z;
    float fr=cam->fwd.x*cam->right.x+cam->fwd.y*cam->right.y+cam->fwd.z*cam->right.z;
    float fu=cam->fwd.x*cam->up.x+cam->fwd.y*cam->up.y+cam->fwd.z*cam->up.z;
    float ru=cam->right.x*cam->up.x+cam->right.y*cam->up.y+cam->right.z*cam->up.z;
    return isfinite(cam->pos.x)&&isfinite(cam->pos.y)&&isfinite(cam->pos.z)&&
           isfinite(fl)&&isfinite(rl)&&isfinite(ul)&&fl>=.81f&&fl<=1.21f&&
           rl>=.81f&&rl<=1.21f&&ul>=.81f&&ul<=1.21f&&
           fabsf(fr)<=.05f&&fabsf(fu)<=.05f&&fabsf(ru)<=.05f;
}

int game_freecam_source(RR_FC_SOURCE* out){
    static uint32_t cached_pid;static uint64_t cached_updater;
    if(!out)return 0;memset(out,0,sizeof(*out));
    if(!game_silent_source(&out->input))return 0;
    uint64_t brain=rr_u64(g_aim_updater+RR_OFF_AIM_BRAIN);
    if(!u_is(brain,"CinemachineBrain")||out->input.frame_pointer!=brain+RR_OFF_FC_BRAIN_FRAME)return 0;
    out->model=rr_u64(brain+RR_OFF_FC_BRAIN_ACTIVE);out->klass=u_klass(out->model);
    if(!u_is(out->model,"MixingCamera")&&!u_is(out->model,"CinemachineMixingCamera")&&!u_is(out->model,"CinemachineVirtualCamera")&&!u_is(out->model,"CinemachineBlendListCamera"))return 0;
    if(cached_pid!=g_rr_pid||!u_is(cached_updater,"BattleUpdater")||
       rr_u64(cached_updater+RR_OFF_FC_OWNER_MODEL)!=g_battle_model||
       rr_u64(cached_updater+RR_OFF_FC_OWNER_INPUT)!=out->input.model||
       rr_u64(cached_updater+RR_OFF_FC_OWNER_AIM)!=g_aim_updater){
        ENTRY_ROOTS roots={0};cached_updater=0;
        if(!entry_roots(&roots)||roots.world!=out->input.world||roots.battle_model!=g_battle_model||
           roots.input!=out->input.model||roots.aim!=g_aim_updater||!roots.updater)return 0;
        cached_updater=roots.updater;cached_pid=g_rr_pid;
    }
    for(int i=0;i<2;++i){
        uint64_t updater=rr_u64(cached_updater+(i?RR_OFF_FC_VEH_TARGET_UPDATER:RR_OFF_FC_TARGET_UPDATER));
        uint64_t expected=rr_u64(g_battle_model+(i?RR_OFF_FC_BATTLE_VEH_TARGET:RR_OFF_FC_BATTLE_TARGET));
        if(!u_is(updater,"TargetUpdater")||!u_is(expected,"TargetModel")||rr_u64(updater+RR_OFF_FC_TARGET_MODEL)!=expected)return 0;
        out->targets[i]=rr_u64(updater+RR_OFF_FC_TARGET_FILTERS);
        if(!u_is(out->targets[i],"TargetSubsystemFilters"))return 0;
        uint64_t klass=u_klass(out->targets[i]);if(!i)out->target_klass=klass;else if(klass!=out->target_klass)return 0;
    }
    return rr_u64(brain+RR_OFF_FC_BRAIN_ACTIVE)==out->model;
}
/* Sample the final displayed pose/lens together, without blending cameras from
 * separate game-update phases. No extrapolation or camera smoothing is applied. */
int game_refresh_render_camera(RR_CAMERA* cam) {
    uint64_t model = g_cam_obj, world = g_world;
    RR_CAMERA next={0};
    if (!cam || !cam->valid || cam->model_source != model || !PL(model) || !PL(world) ||
        !camera_read_final(model,&next))return 0;
    float dx = next.pos.x-cam->pos.x, dy = next.pos.y-cam->pos.y, dz = next.pos.z-cam->pos.z;
    if (dx*dx + dy*dy + dz*dz > 100.0f ||
        model != g_cam_obj || world != g_world) return 0;
    *cam = next;
    return 1;
}

/* Init. */

/* VAD discovery. */
/* Rebuild the region list from the target process before discovery.
 * Committed regions can be freed or reused during a session, so saved ranges
 * are search hints rather than proof that an address remains readable.
 */


static int list_regions(RR_HEAP* out, int max, uint64_t min_bytes) {
    uint64_t a = 0x10000ULL, hi = 0x7FFFFFFFFFFFULL;
    int n = 0;
    while (a < hi && n < max) {
        RR_REGION r;
        if (!rr_query_region(a, &r)) { a += 0x10000; continue; }
        if (r.size == 0) break;
        if (r.state == 0x1000 && r.size >= min_bytes && (r.protect & 0xEE)) {
            out[n].base = r.base;
            out[n].size = r.size;
            n++;
        }
        uint64_t next = r.base + r.size;
        if (next <= a) break;
        a = next;
    }
    return n;
}

static void find_heap_regions(void) {
    g_nregions = list_regions(g_regions, RR_MAX_REGIONS, 1ULL << 12);
    g_nheap = 0;
    for (int k = 0; k < g_nregions && g_nheap < RR_MAX_HEAP; k++)
        g_heap[g_nheap++] = g_regions[k];
}

/* Parallel pattern scan inside one region (metadata strings). */
typedef struct {
    uint64_t lo, hi;
    const uint8_t* pat;
    int plen;
    volatile LONG found;
    uint64_t addr;
} PAT_CTX;

static DWORD WINAPI pat_thread(LPVOID p) {
    PAT_CTX* c = (PAT_CTX*)p;
    static __declspec(thread) uint8_t buf[0x10000 + 128];
    for (uint64_t a = c->lo; a < c->hi; a += 0x10000) {
        if (InterlockedCompareExchange(&c->found, 0, 0)) return 0;
        size_t n = (size_t)((c->hi - a) < 0x10000 ? (c->hi - a) : 0x10000);
        if (!rr_read(a, buf, n)) continue;
        for (size_t i = 0; i + (size_t)c->plen <= n; i++) {
            if (memcmp(buf + i, c->pat, (size_t)c->plen) != 0) continue;
            c->addr = a + i;
            InterlockedExchange(&c->found, 1);
            return 0;
        }
    }
    return 0;
}

static uint64_t scan_pattern(uint64_t base, uint64_t size, const uint8_t* pat, int plen) {
    if (size < (uint64_t)plen) return 0;
    PAT_CTX c[SCAN_THREADS];
    HANDLE th[SCAN_THREADS];
    uint64_t span = size / SCAN_THREADS;
    if (span < 0x10000) span = 0x10000;
    for (int i = 0; i < SCAN_THREADS; i++) {
        c[i].lo = base + span * (uint64_t)i;
        c[i].hi = (i == SCAN_THREADS - 1) ? base + size : base + span * (uint64_t)(i + 1);
        c[i].pat = pat;
        c[i].plen = plen;
        c[i].found = 0;
        c[i].addr = 0;
        th[i] = CreateThread(NULL, 0, pat_thread, &c[i], 0, NULL);
    }
    WaitForMultipleObjects(SCAN_THREADS, th, TRUE, INFINITE);
    uint64_t hit = 0;
    for (int i = 0; i < SCAN_THREADS; i++) { CloseHandle(th[i]); if (c[i].found) hit = c[i].addr; }
    return hit;
}

/* Resolve an Il2CppClass without any cached address: scan the committed
 * regions for the class name string, then look for the class struct that
 * points at it. */
/* Class resolution. */
/* Resolve a class in three stages: collect name strings, collect candidate
 * class structures that reference them, then seek a plausible live instance.
 * These checks reduce false matches in metadata that repeats the same name.
 */

#define MAX_HITS 64
#define MAX_CANDS 16

static uint64_t g_hits[MAX_HITS];
static volatile LONG g_nhits;
static uint64_t g_cands[MAX_CANDS];
static int g_ncands;

/* Collect every occurrence of the name inside one region (parallel). */
typedef struct {
    uint64_t lo, hi;
    const uint8_t* pat;
    int plen;
} HIT_CTX;

static DWORD WINAPI hit_thread(LPVOID p) {
    HIT_CTX* c = (HIT_CTX*)p;
    static __declspec(thread) uint8_t buf[0x10000 + 128];
    for (uint64_t a = c->lo; a < c->hi; a += 0x10000) {
        size_t n = (size_t)((c->hi - a) < 0x10000 ? (c->hi - a) : 0x10000);
        if (!rr_read(a, buf, n)) continue;
        for (size_t i = 0; i + (size_t)c->plen <= n; i++) {
            if (memcmp(buf + i, c->pat, (size_t)c->plen) != 0) continue;
            LONG k = InterlockedIncrement(&g_nhits) - 1;
            if (k < MAX_HITS) g_hits[k] = a + i;
        }
    }
    return 0;
}

static void collect_hits(const char* name) {
    uint8_t pat[96];
    size_t len = strlen(name);
    if (len >= sizeof(pat)) return;
    memcpy(pat, name, len);
    g_nhits = 0;
    for (int r = 0; r < g_nregions; r++) {
        if (g_regions[r].size < (1ULL << 20)) continue;
        HIT_CTX c[SCAN_THREADS];
        HANDLE th[SCAN_THREADS];
        uint64_t span = g_regions[r].size / SCAN_THREADS;
        if (span < 0x10000) span = 0x10000;
        for (int i = 0; i < SCAN_THREADS; i++) {
            c[i].lo = g_regions[r].base + span * (uint64_t)i;
            c[i].hi = (i == SCAN_THREADS - 1) ? g_regions[r].base + g_regions[r].size
                                              : g_regions[r].base + span * (uint64_t)(i + 1);
            c[i].pat = pat;
            c[i].plen = (int)len;
            th[i] = CreateThread(NULL, 0, hit_thread, &c[i], 0, NULL);
        }
        WaitForMultipleObjects(SCAN_THREADS, th, TRUE, INFINITE);
        for (int i = 0; i < SCAN_THREADS; i++) CloseHandle(th[i]);
        if (g_nhits >= MAX_HITS) break;
    }
}

static int is_hit(uint64_t v) {
    LONG n = g_nhits < MAX_HITS ? g_nhits : MAX_HITS;
    for (LONG i = 0; i < n; i++) if (g_hits[i] == v) return 1;
    return 0;
}

static void add_cand(uint64_t k) {
    for (int i = 0; i < g_ncands; i++) if (g_cands[i] == k) return;
    if (g_ncands < MAX_CANDS) g_cands[g_ncands++] = k;
}

/* One pass over the committed regions: any qword matching a name occurrence is
 * a potential Il2CppClass.name pointer. */
static void collect_candidates(const char* name) {
    g_ncands = 0;
    static uint8_t buf[0x10000];
    for (int r = 0; r < g_nregions && g_ncands < MAX_CANDS; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (!is_hit(v)) continue;
                uint64_t k = a + i - 0x10;
                if (class_named(k, name)) add_cand(k);
            }
        }
    }
}

/* Accept candidates with a matching class word, a readable transform
 * pointer and finite coordinates. These are plausibility checks.
 */
static int probe_class(uint64_t klass) {
    static uint8_t buf[0x10000];
    for (int r = 0; r < g_nregions; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != klass) continue;
                uint64_t obj = a + i;
                uint64_t tr = rr_u64(obj + RR_OFF_CHAR_TRANSFORM);
                if (!PL(tr)) continue;
                float f[6];
                if (!rr_read(tr + RR_OFF_CTM_X, f, sizeof(f))) continue;
                if (!isfinite(f[0]) || !isfinite(f[1]) || !isfinite(f[2])) continue;
                if (fabsf(f[0]) > 500000.0f || fabsf(f[1]) > 500000.0f || fabsf(f[2]) > 500000.0f) continue;
                return 1;
            }
        }
    }
    return 0;
}

/* Camera classes cannot be validated with the character probe: their fields are
 * floats, not a transform pointer. Probe with camera_validate instead. */
static int probe_camera_class(uint64_t klass) {
    static uint8_t buf[0x10000];
    for (int r = 0; r < g_nregions; r++) {
        uint64_t lo = g_regions[r].base, hi = lo + g_regions[r].size;
        if (g_regions[r].size < 0x1000) continue;
        for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
            size_t sz = (size_t)((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
            if (!rr_read(a, buf, sz)) continue;
            for (size_t i = 0; i + 8 <= sz; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v != klass) continue;
                if (camera_validate(a + i)) return 1;
            }
        }
    }
    return 0;
}

static uint64_t resolve_camera_class(const char* name) {
    collect_hits(name);
    if (!g_nhits) return 0;
    collect_candidates(name);
    for (int i = 0; i < g_ncands; i++)
        if (probe_camera_class(g_cands[i])) return g_cands[i];
    return 0;
}

static uint64_t resolve_class(const char* name) {
    collect_hits(name);
    snprintf(g_dbg, sizeof(g_dbg), "hits=%ld", (long)(g_nhits < MAX_HITS ? g_nhits : MAX_HITS));
    if (!g_nhits) return 0;
    collect_candidates(name);
    snprintf(g_dbg, sizeof(g_dbg), "hits=%ld cands=%d",
             (long)(g_nhits < MAX_HITS ? g_nhits : MAX_HITS), g_ncands);
    for (int i = 0; i < g_ncands; i++) {
        if (probe_class(g_cands[i])) {
            snprintf(g_dbg, sizeof(g_dbg), "hits=%ld cands=%d accepted=%llX",
                     (long)(g_nhits < MAX_HITS ? g_nhits : MAX_HITS), g_ncands,
                     (unsigned long long)g_cands[i]);
            return g_cands[i];
        }
    }
    return 0;
}

/* Transform pool. */
typedef struct {
    const ENT_CACHE* src;
    const uint16_t*  idx;
    int              count;
    int              need;
    float           (*dst)[6];
    uint8_t*         ok;
    volatile LONG    next;
    volatile LONG    done;
    volatile LONG    run;
} XF_JOB;

static XF_JOB   g_xf;
static HANDLE   g_xf_sem;
static HANDLE   g_xf_done;
static int      g_xf_started;

static DWORD WINAPI xf_thread(LPVOID p) {
    (void)p;
    for (;;) {
        WaitForSingleObject(g_xf_sem, INFINITE);
        if (game_stopping() || !InterlockedCompareExchange(&g_xf.run, 0, 0)) return 0;
        for (;;) {
            LONG k = InterlockedIncrement(&g_xf.next) - 1;
            if (k >= g_xf.count) break;
            int i = g_xf.idx ? g_xf.idx[k] : (int)k;
            if (i >= RR_MAX_PLAYERS) continue;
            g_xf.ok[i] = rr_read(g_xf.src[i].tr + RR_OFF_CTM_X, g_xf.dst[i], TR_READ_LEN) ? 1 : 0;
        }
        if (InterlockedIncrement(&g_xf.done) == g_xf.need) SetEvent(g_xf_done);
    }
    return 0;
}

static void xf_pool_init(void) {
    if (g_xf_started) return;
    g_xf_sem = CreateSemaphore(NULL, 0, XF_THREADS * 4, NULL);
    g_xf_done = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (!g_xf_sem || !g_xf_done) return;
    for (int i = 0; i < XF_THREADS; i++) {
        HANDLE thread=CreateThread(NULL,0,xf_thread,NULL,0,NULL);
        if(thread)CloseHandle(thread);
    }
    g_xf_started = 1;
}

static int xf_read_idx(const ENT_CACHE* src, const uint16_t* idx, int count,
                       float (*dst)[6], uint8_t* ok) {
    if (count <= 0) return 0;

    /* Prefer the batch IOCTL when supported. Retry it periodically after a
     * failure so a transient transport error does not permanently select the
     * thread-pool fallback.
     */
    static unsigned batch_retries;
    if (g_batch_state < 0 && (++batch_retries % 128u) == 0u) g_batch_state = 0;
    if (g_batch_state >= 0 && count <= BATCH_MAX) {
        static RR_RD_REQ reqs[BATCH_MAX];
        for (int k = 0; k < count; k++) {
            int i = idx[k];
            reqs[k].addr = src[i].tr + RR_OFF_CTM_X;
            reqs[k].size = TR_READ_LEN;
            reqs[k].dst = dst[i];
        }
        int r = rr_read_batch(reqs, count);
        if (r == -1) {
            g_batch_state = -1;
        } else {
            int good = 0;
            for (int k = 0; k < count; k++) {
                int i = idx[k];
                const float* f = dst[i];
                ok[i] = (f[0] != 0.0f || f[1] != 0.0f || f[2] != 0.0f ||
                         f[3] != 0.0f || f[4] != 0.0f || f[5] != 0.0f) ? 1 : 0;
                good += ok[i];
            }
            return good;
        }
    }

    if (!g_xf_started || count <= 3) {
        for (int k = 0; k < count; k++) {
            int i = idx[k];
            ok[i] = rr_read(src[i].tr + RR_OFF_CTM_X, dst[i], TR_READ_LEN) ? 1 : 0;
        }
        return count;
    }

    g_xf.src = src;
    g_xf.idx = idx;
    g_xf.count = count;
    g_xf.dst = dst;
    g_xf.ok = ok;
    g_xf.next = 0;
    g_xf.done = 0;
    int workers = count < XF_THREADS ? count : XF_THREADS;
    g_xf.need = workers;
    InterlockedExchange(&g_xf.run, 1);
    ReleaseSemaphore(g_xf_sem, workers, NULL);
    WaitForSingleObject(g_xf_done, 50);
    return count;
}

static int xf_read(const ENT_CACHE* src, int n, float (*dst)[6], uint8_t* ok) {
    static uint16_t all[RR_MAX_PLAYERS];
    int c = n < RR_MAX_PLAYERS ? n : RR_MAX_PLAYERS;
    for (int i = 0; i < c; i++) all[i] = (uint16_t)i;
    return xf_read_idx(src, all, c, dst, ok);
}

/* Skeleton. */
typedef struct { uint64_t cfg; int count, stride, loff, length, group[4]; int ok; } SKELCFG;
static SKELCFG g_skelcfg;

static int skel_config(uint64_t cfg) {
    if (g_skelcfg.ok && g_skelcfg.cfg == cfg) return 1;
    memset(&g_skelcfg, 0, sizeof(g_skelcfg));
    int count = rr_i32(cfg + 0x10);
    int stride = rr_i32(cfg + 0x14);
    int loff = rr_i32(cfg + 0x18);
    int length = rr_i32(cfg + 0x20);
    int group[4] = { rr_i32(cfg + 0x48), rr_i32(cfg + 0x44), rr_i32(cfg + 0x40), rr_i32(cfg + 0x38) };
    if (count < 2 || count > RR_MAX_BONES || stride < 9 || stride > 16 || loff < 0 || loff + 3 >= stride || length < 0 || length >= stride) return 0;
    for (int i = 0; i < 4; ++i) if (group[i] < 0 || group[i] >= count) return 0;
    g_skelcfg.cfg = cfg;
    g_skelcfg.count = count;
    g_skelcfg.stride = stride;
    g_skelcfg.loff = loff;
    g_skelcfg.length = length;
    memcpy(g_skelcfg.group, group, sizeof(group));
    g_skelcfg.ok = 1;
    return 1;
}

static int build_bones(uint64_t skel, float yaw, float px, float py, float pz,
                       float out[RR_MAX_BONES][3]) {
    if (!PL(skel)) return 0;
    uint64_t cfg = rr_u64(skel + 0x10);
    uint64_t arr = rr_u64(skel + 0x18);
    if (!PL(cfg) || !PL(arr)) return 0;
    if (!skel_config(cfg)) return 0;
    int count = g_skelcfg.count, stride = g_skelcfg.stride, loff = g_skelcfg.loff;

    static float bd[128];
    int need = count * stride;
    if (need > (int)(sizeof(bd) / sizeof(bd[0]))) return 0;
    if (!rr_read(arr + 0x20, bd, (size_t)need * 4)) return 0;

    float q[4] = { 0, 0, 0, 1 };
    float p[3] = { 0, 0, 0 };
    float s = sinf(yaw), c = cosf(yaw);
    for (int i = 0; i < count; i++) {
        const float* b = bd + (size_t)i * (size_t)stride;
        float lx = b[loff+0], ly = b[loff+1], lz = b[loff+2], lw = b[loff+3];
        float len = b[g_skelcfg.length];
        float qlen = lx*lx + ly*ly + lz*lz + lw*lw;
        if (!isfinite(qlen) || qlen < 0.25f || qlen > 2.25f || !isfinite(len) || len < 0 || len > 3.0f) return 0;
        float ax=q[0], ay=q[1], az=q[2], aw=q[3];
        q[0] = aw*lx + ax*lw + ay*lz - az*ly;
        q[1] = aw*ly - ax*lz + ay*lw + az*lx;
        q[2] = aw*lz + ax*ly - ay*lx + az*lw;
        q[3] = aw*lw - ax*lx - ay*ly - az*lz;

        float vx = 0, vy = 0, vz = len;
        float cx = q[1]*vz - q[2]*vy;
        float cy = q[2]*vx - q[0]*vz;
        float cz = q[0]*vy - q[1]*vx;
        float dx = vx + 2*(q[3]*cx + q[1]*cz - q[2]*cy);
        float dy = vy + 2*(q[3]*cy + q[2]*cx - q[0]*cz);
        float dz = vz + 2*(q[3]*cz + q[0]*cy - q[1]*cx);
        if (i > 0) { p[0] += dx; p[1] += dy; p[2] += dz; }

        float wx = p[0], wy = p[2], wz = p[1];
        out[i][0] = px + wx * c + wz * s;
        out[i][1] = py + wy;
        out[i][2] = pz - wx * s + wz * c;
        if (!isfinite(out[i][0]) || !isfinite(out[i][1]) || !isfinite(out[i][2]) ||
            fabsf(out[i][0] - px) > 4 || fabsf(out[i][1] - py) > 4 || fabsf(out[i][2] - pz) > 4) return 0;
    }
    return count;
}

/* Unity 6 native TransformAccess: a 48-byte local TRS array and a parent
 * index array. Both are read in two bounded snapshots per character. */
static int mesh_point(const MESH_TRS* trs, const int* parents, int count, int index, RR_V3* out) {
    if (index < 0 || index >= count) return 0;
    RR_V3 v = { trs[index].p[0], trs[index].p[1], trs[index].p[2] };
    int parent = parents[index], steps = 0;
    while (parent >= 0 && parent < count && steps++ < 128) {
        const MESH_TRS* m = &trs[parent];
        float x=v.x*m->s[0], y=v.y*m->s[1], z=v.z*m->s[2];
        float qx=m->q[0], qy=m->q[1], qz=m->q[2], qw=m->q[3];
        float tx=2*(qy*z-qz*y), ty=2*(qz*x-qx*z), tz=2*(qx*y-qy*x);
        v.x=m->p[0]+x+qw*tx+(qy*tz-qz*ty);
        v.y=m->p[1]+y+qw*ty+(qz*tx-qx*tz);
        v.z=m->p[2]+z+qw*tz+(qx*ty-qy*tx);
        parent = parents[parent];
    }
    if (parent != -1 || !isfinite(v.x) || !isfinite(v.y) || !isfinite(v.z)) return 0;
    *out = v; return 1;
}

static int read_mesh_array(uint64_t address, void* dst, size_t size) {
    for (size_t off=0;off<size;) {
        size_t part=size-off; if (part>0x10000) part=0x10000;
        if (!rr_read(address+off,(uint8_t*)dst+off,part)) return 0;
        off+=part;
    }
    return 1;
}





/* Bound the hot-path reads to the mapped joints and their ancestors. */
static void cache_mesh_span(ENT_CACHE* e, const int* parents, int count) {
    int first = count, last = -1;
    for (int i = 0; i < 5 + RR_CHAM_BONES; ++i) {
        int index = i < 5 ? e->mesh_idx[i] : e->cham_idx[i - 5];
        int depth = 0;
        while (index >= 0 && index < count && depth++ < 128) {
            if (index < first) first = index;
            if (index > last) last = index;
            index = parents[index];
        }
        if (index != -1) return;
    }
    e->mesh_first = first;
    e->mesh_span = last - first + 1;
}

/* Bind the complete renderer palette by exact native joint names within the
 * anchored spine subtree. Facial joints and attachment placeholders cannot
 * safely be disambiguated from similar rest translations alone. */
static int native_joint_belongs(uint64_t native, uint64_t hierarchy, int index) {
    uint8_t fields[12]; uint64_t owner; int slot;
    if (!PL(native) || !rr_read(native+0x28,fields,sizeof(fields))) return 0;
    memcpy(&owner,fields,8); memcpy(&slot,fields+8,4);
    return owner==hierarchy && slot==index;
}

static void cache_cham_rig(ENT_CACHE* e, const ENT_CACHE* previous) {
    uint64_t h=e->mesh_h, matrices=rr_u64(h+0x18), parent_addr=rr_u64(h+0x20), pointer_addr=rr_u64(h+0x30);
    int count=rr_i32(h+0x10);
    if (count<1 || count>2048 || !PL(matrices) || !PL(parent_addr) || !PL(pointer_addr)) return;
    int parents[2048], map[RR_CHAM_BONES]; uint64_t slots[2048];
    if (!read_mesh_array(pointer_addr,slots,(size_t)count*sizeof(slots[0])) ||
        !read_mesh_array(parent_addr,parents,(size_t)count*sizeof(parents[0]))) return;
    int spine2=e->mesh_idx[3];
    if (spine2<0 || spine2>=count) return;
    map[0]=parents[spine2]; map[1]=spine2; map[2]=e->mesh_idx[2]; map[3]=e->mesh_idx[1]; map[4]=e->mesh_idx[0];
    for (int b=0;b<5;++b) {
        if (map[b]<0 || map[b]>=count || !PL(slots[map[b]]) ||
            (b>0 && parents[map[b]]!=map[b-1])) return;
    }
    if (previous && previous->cham_ready && previous->mesh_native[0]==e->mesh_native[0]) {
        int valid=1,complete=1;
        for (int b=0;b<5;++b) if (previous->cham_idx[b]!=map[b]) valid=0;
        for (int b=0;b<RR_CHAM_BONES;++b) {
            int idx=previous->cham_idx[b];
            if(idx<0 && !rr_cham_bones[b].required){complete=0;continue;}
            if (idx<0 || idx>=count || !PL(previous->cham_native[b]) || slots[idx]!=previous->cham_native[b] ||
                !native_joint_belongs(slots[idx],h,idx)) { valid=0; break; }
        }
        if (valid && complete && rr_rig_mapping_valid(previous->cham_idx,parents,count)) {
            memcpy(e->cham_idx,previous->cham_idx,sizeof(e->cham_idx));
            memcpy(e->cham_native,previous->cham_native,sizeof(e->cham_native));
            cache_mesh_span(e, parents, count);
            e->cham_ready=1; return;
        }
    }
    for (int b=5;b<RR_CHAM_BONES;++b) map[b]=-1;
    for (int i=0;i<count;++i) {
        if (!PL(slots[i]) || !rr_rig_descendant(parents,count,i,map[0]) || !native_joint_belongs(slots[i],h,i)) continue;
        uint64_t object=rr_u64(slots[i]+0x20);
        char name[128];
        if (!PL(object) || !ascii_at(rr_u64(object+0x50),name,sizeof(name))) continue;
        for (int b=0;b<RR_CHAM_BONES;++b) {
            if (strcmp(name,rr_cham_bones[b].name)) continue;
            if(map[b]==-2)break;
            if (map[b]>=0 && map[b]!=i) {
                
                if(rr_cham_bones[b].required)return;
                map[b]=-2;break;
            }
            map[b]=i;
            
            break;
        }
    }
    for(int b=0;b<RR_CHAM_BONES;++b)if(map[b]<0)map[b]=-1;
    rr_rig_prune_optional(map,parents,count);
    if (!rr_rig_mapping_valid(map,parents,count)) {
        
        return;
    }

    for (int b=0;b<RR_CHAM_BONES;++b) { e->cham_idx[b]=map[b]; e->cham_native[b]=map[b]>=0?slots[map[b]]:0; }
    cache_mesh_span(e, parents, count);
    e->cham_ready=1;
}

static void cham_matrix_multiply(const float a[12], const float b[12], float out[12]) {
    for (int r=0;r<3;++r) {
        for (int c=0;c<3;++c)
            out[r*4+c]=a[r*4]*b[c]+a[r*4+1]*b[4+c]+a[r*4+2]*b[8+c];
        out[r*4+3]=a[r*4]*b[3]+a[r*4+1]*b[7]+a[r*4+2]*b[11]+a[r*4+3];
    }
}

static int cham_local_matrix(const MESH_TRS* t, float m[12]) {
    float x=t->q[0],y=t->q[1],z=t->q[2],w=t->q[3], sx=t->s[0],sy=t->s[1],sz=t->s[2];
    float norm=x*x+y*y+z*z+w*w;
    if (!isfinite(norm) || norm<0.25f || norm>2.25f || !isfinite(sx) || !isfinite(sy) || !isfinite(sz) ||
        !isfinite(t->p[0]) || !isfinite(t->p[1]) || !isfinite(t->p[2])) return 0;
    m[0]=(1-2*(y*y+z*z))*sx; m[1]=2*(x*y-z*w)*sy; m[2]=2*(x*z+y*w)*sz; m[3]=t->p[0];
    m[4]=2*(x*y+z*w)*sx; m[5]=(1-2*(x*x+z*z))*sy; m[6]=2*(y*z-x*w)*sz; m[7]=t->p[1];
    m[8]=2*(x*z-y*w)*sx; m[9]=2*(y*z+x*w)*sy; m[10]=(1-2*(x*x+y*y))*sz; m[11]=t->p[2];
    return 1;
}

static int vehicle_cham_matrix(const MESH_TRS* chain, int depth, float matrix[12]) {
    if (depth < 1 || depth > RR_VEHICLE_POSE_DEPTH) return 0;
    for (int i = depth - 1; i >= 0; --i) {
        MESH_TRS trs = chain[i];
        float norm = 0.0f;
        for (int axis = 0; axis < 4; ++axis) norm += trs.q[axis] * trs.q[axis];
        if (!(norm >= 0.9f && norm <= 1.1f)) return 0;
        float inverse_norm = 1.0f / sqrtf(norm);
        for (int axis = 0; axis < 4; ++axis) trs.q[axis] *= inverse_norm;
        float local[12];
        if (!cham_local_matrix(&trs, local)) return 0;
        if (i == depth - 1) memcpy(matrix, local, sizeof(local));
        else {
            float combined[12];
            cham_matrix_multiply(matrix, local, combined);
            memcpy(matrix, combined, sizeof(combined));
        }
    }
    return fabsf(matrix[3]) <= 500000.0f && fabsf(matrix[7]) <= 500000.0f &&
           fabsf(matrix[11]) <= 500000.0f;
}

typedef struct { int valid; float matrix[12]; } VEH_CHAM_POSE;
typedef struct {
    uint64_t world, object, links[RR_VEHICLE_POSE_DEPTH];
    int id, depth;
    DWORD valid_at;
} VEH_CHAM_KEY;

static void read_vehicle_pose_batch(RR_RD_REQ* requests, int count) {
    if (g_batch_state >= 0 && rr_read_batch(requests, count) >= 0) {
        g_batch_state = 1;
        return;
    }
    if (g_batch_state == 0) g_batch_state = -1;
    for (int i = 0; i < count; ++i) {
        MESH_TRS* trs = requests[i].dst;
        if (!rr_read(requests[i].addr, trs, sizeof(*trs))) trs->q[3] = NAN;
    }
}

static const VEH_CHAM_POSE* sample_vehicle_poses(const VEH_CACHE* vehicles, int count,
                                                 unsigned generation, DWORD now) {
    static VEH_CHAM_POSE poses[RR_MAX_VEHICLES];
    static MESH_TRS chains[RR_MAX_VEHICLES][RR_VEHICLE_POSE_DEPTH];
    static VEH_CHAM_KEY keys[RR_MAX_VEHICLES];
    static unsigned last_generation;
    static DWORD last_sample;
    if (!g_pose_clock_changed && last_generation == generation &&
        now - last_sample < (g_batch_state < 0 ? 8u : 4u)) return poses;
    last_generation = generation;
    last_sample = now;

    RR_RD_REQ requests[BATCH_MAX];
    int requested = 0;
    for (int i = 0; i < count; ++i) {
        for (int link = 0; link < vehicles[i].render_depth; ++link) {
            MESH_TRS* trs = &chains[i][link];
            trs->q[3] = NAN;
            requests[requested++] = (RR_RD_REQ){ vehicles[i].render_trs[link], sizeof(*trs), trs };
            if (requested == BATCH_MAX) {
                read_vehicle_pose_batch(requests, requested);
                requested = 0;
            }
        }
    }
    if (requested) read_vehicle_pose_batch(requests, requested);
    for (int i = 0; i < count; ++i) {
        const VEH_CACHE* vehicle = &vehicles[i];
        VEH_CHAM_KEY* key = &keys[i];
        int same_pose = key->world == g_world && key->object == vehicle->obj && key->id == vehicle->id &&
            key->depth == vehicle->render_depth && vehicle->render_depth > 0 &&
            memcmp(key->links, vehicle->render_trs, vehicle->render_depth * sizeof(key->links[0])) == 0;
        float matrix[12];
        if (vehicle_cham_matrix(chains[i], vehicle->render_depth, matrix)) {
            DWORD elapsed = now - key->valid_at;
            if (same_pose && poses[i].valid && elapsed > 0 && elapsed < 100) {
                float dx=matrix[3]-poses[i].matrix[3], dy=matrix[7]-poses[i].matrix[7];
                float dz=matrix[11]-poses[i].matrix[11];
                if (dx*dx+dy*dy+dz*dz < 4.0f) {
                    float blend=(float)elapsed/((float)elapsed+3.0f);
                    for (int c=0;c<12;++c)
                        matrix[c]=poses[i].matrix[c]+(matrix[c]-poses[i].matrix[c])*blend;
                }
            }
            memcpy(poses[i].matrix, matrix, sizeof(matrix));
            poses[i].valid = 1;
            key->world = g_world;
            key->object = vehicle->obj;
            key->id = vehicle->id;
            key->depth = vehicle->render_depth;
            memcpy(key->links, vehicle->render_trs, key->depth * sizeof(key->links[0]));
            key->valid_at = now;
        } else if (!same_pose || now - key->valid_at > 80) {
            poses[i].valid = 0;
        }
    }
    return poses;
}

static int cham_world_matrix(int index, int count, const MESH_TRS* trs, const int* parents,
                             float world[][12], uint8_t* ready) {
    int path[128], length=0, i=index;
    while (i>=0 && i<count && !ready[i]) {
        if (length>=128) return 0;
        for (int k=0;k<length;++k) if (path[k]==i) return 0;
        path[length++]=i; i=parents[i];
    }
    if (i!=-1 && (i<0 || i>=count)) return 0;
    while (length) {
        int node=path[--length], parent=parents[node]; float local[12];
        if (!cham_local_matrix(&trs[node],local)) return 0;
        if (parent<0) memcpy(world[node],local,sizeof(local));
        else { if (!ready[parent]) return 0; cham_matrix_multiply(world[parent],local,world[node]); }
        ready[node]=1;
    }
    return 1;
}

static int build_cham_skin(const ENT_CACHE* e, RR_PLAYER* p, const MESH_TRS* trs,
                            const int* parents, const uint64_t* slots, int first, int count) {
    if (!e->cham_ready) return 0;
    float world[2048][12]; uint8_t ready[2048]={0};
    for (int b=0;b<RR_CHAM_BONES;++b) {
        for(int k=0;k<3;++k)p->bone[b][k]=NAN;
        for(int k=0;k<12;++k)p->cham_skin[b][k]=NAN;
        int idx=e->cham_idx[b]-first;
        if (idx<0 || idx>=count || !PL(e->cham_native[b]) || slots[idx]!=e->cham_native[b] ||
            !cham_world_matrix(idx,count,trs,parents,world,ready)) {
            if(rr_cham_bones[b].required)return 0;continue;
        }
        float dx=world[idx][3]-p->pos.x, dy=world[idx][7]-p->pos.y, dz=world[idx][11]-p->pos.z;
        if (!isfinite(dx) || !isfinite(dy) || !isfinite(dz) || dx*dx+dy*dy+dz*dz>36.0f) {
            if(rr_cham_bones[b].required)return 0;continue;
        }
        float skin[12]; int valid=1;
        cham_matrix_multiply(world[idx],rr_cham_bones[b].bind,skin);
        for (int component=0;component<12;++component)
            if (!isfinite(skin[component])) valid=0;
        if(!valid){if(rr_cham_bones[b].required)return 0;continue;}
        memcpy(p->cham_skin[b],skin,sizeof(skin));
        p->bone[b][0]=world[idx][3];
        p->bone[b][1]=world[idx][7];
        p->bone[b][2]=world[idx][11];
    }
    p->nbones=RR_CHAM_BONES; p->full_rig=1;
    p->bone_group[0]=RR_RIG_M_HEAD_1_JNT; p->bone_group[1]=RR_RIG_M_NECK_JNT;
    p->bone_group[2]=RR_RIG_M_SPINE_3_JNT; p->bone_group[3]=RR_RIG_M_SPINE_1_JNT;
    p->cham_valid=1; return 1;
}

static void reuse_cham_pose(const ENT_CACHE* e, const MOTION* m, RR_PLAYER* p,
                            RR_V3 origin, DWORD now) {
    if (!m->mesh_cham_valid || now - m->cham_time >= 100 ||
        (e->mesh_h && (m->mesh_h != e->mesh_h || m->mesh_head != e->mesh_native[0])) ||
        (e->cham_ready && m->cham_root != e->cham_native[0])) return;
    float dx = origin.x - m->cham_origin.x;
    float dy = origin.y - m->cham_origin.y;
    float dz = origin.z - m->cham_origin.z;
    if (dx*dx + dy*dy + dz*dz >= 0.25f) return;
    memcpy(p->cham_skin, m->cham_skin, sizeof(p->cham_skin));
    p->cham_sample_at = m->cham_time;
    p->cham_rig = m->cham_root;
    p->cham_valid = 1;
}

/* A single failed mesh read must not jump the box and skeleton back to the
 * replicated transform while the previous rendered pose is still valid. */
static int reuse_mesh_pose(const ENT_CACHE* e, const MOTION* m, RR_PLAYER* p,
                           RR_V3 origin, DWORD now) {
    if (!m->mesh_valid || m->mesh_nbones<1 || m->mesh_nbones>RR_MAX_BONES ||
        now - m->mesh_time >= 100 || !PL(e->mesh_h) ||
        m->mesh_h != e->mesh_h || m->mesh_head != e->mesh_native[0] ||
        m->mesh_cham_ready != e->cham_ready ||
        (e->cham_ready && m->cham_root != e->cham_native[0])) return 0;
    float dx = origin.x - m->mesh_origin.x, dy = origin.y - m->mesh_origin.y;
    float dz = origin.z - m->mesh_origin.z;
    if (dx*dx + dy*dy + dz*dz >= 0.25f) return 0;
    memcpy(p->bone, m->mesh_bone, sizeof(m->mesh_bone));
    p->pose_sample_at=m->mesh_time;
    p->nbones=m->mesh_nbones; p->mesh_bones=1; p->full_rig=m->mesh_full_rig;
    memcpy(p->bone_group,m->mesh_group,sizeof(p->bone_group));
    if (p->full_rig) { p->pos=m->mesh_feet; p->head=m->mesh_top; }
    return 1;
}



/* Diagnostic only: compare local bone rotations, before bind matrices or
 * smoothing. Also compare two immediate reads of the same native slots. */




static void filter_arm_branches(const ENT_CACHE* e,MOTION* motion,MESH_TRS* trs,int first,int count,
                                DWORD now) {
    if(!motion || !e->cham_ready)return;
    int reset=!motion->mesh_valid || motion->mesh_h!=e->mesh_h || motion->mesh_head!=e->mesh_native[0] ||
              motion->cham_root!=e->cham_native[0] || now-motion->mesh_time>=100;
    const int chain_parents[4]={-1,0,1,2};
    MESH_TRS torso[4];float torso_q[4][4];int valid_torso=1;
    for(int b=0;b<4;++b) {
        int index=e->cham_idx[b]-first;
        if(index<0 || index>=count){valid_torso=0;break;}
        torso[b]=trs[index];memcpy(torso_q[b],torso[b].q,sizeof(torso_q[b]));
    }
    RR_V3 torso_tip;
    if(valid_torso && mesh_point(torso,chain_parents,4,3,&torso_tip)) {
        int hold=rr_pose_gate_hold(&motion->torso_gate,torso_q,4,&torso_tip.x,now,reset);
        for(int b=0;b<4;++b) {
            if(hold)trs[e->cham_idx[b]-first]=motion->torso_trs[b];
            else motion->torso_trs[b]=torso[b];
        }
    }
    /* Head rotation is outside the spine/neck chain. Hold its facial subtree
       with it, so the face never mixes a transient head with accepted bones. */
    int head_index=e->cham_idx[RR_RIG_M_HEAD_1_JNT]-first;
    if(head_index>=0 && head_index<count) {
        float head_q[4][4]={0};memcpy(head_q[0],trs[head_index].q,sizeof(head_q[0]));
        int hold=rr_pose_gate_hold(&motion->head_gate,head_q,1,trs[head_index].p,now,reset);
        for(int b=RR_RIG_M_HEAD_1_JNT;b<RR_RIG_L_ARM_0_JNT;++b) {
            int index=e->cham_idx[b]-first,saved=b-RR_RIG_M_HEAD_1_JNT;
            if(index<0 || index>=count)continue;
            if(hold)trs[index]=motion->head_trs[saved];
            else motion->head_trs[saved]=trs[index];
        }
    }
    const int starts[2]={RR_RIG_L_ARM_0_JNT,RR_RIG_R_ARM_0_JNT};
    const int ends[2]={RR_RIG_L_ARMTWIST_JNT,RR_RIG_R_ARMTWIST_JNT};
    for(int side=0;side<2;++side) {
        float q[4][4];MESH_TRS branch[4];int valid=1;
        for(int j=0;j<4;++j) {
            int index=e->cham_idx[starts[side]+j]-first;
            if(index<0 || index>=count) {valid=0;break;}
            memcpy(q[j],trs[index].q,sizeof(q[j]));
            branch[j]=trs[index];
        }
        if(!valid)continue;
        RR_V3 tip;
        if(!mesh_point(branch,chain_parents,4,3,&tip))continue;
        int hold=rr_pose_gate_hold(&motion->arm_gate[side],q,4,&tip.x,now,reset);
        for(int b=starts[side];b<=ends[side];++b) {
            int index=e->cham_idx[b]-first, saved=b-RR_RIG_L_ARM_0_JNT;
            if(index<0 || index>=count)continue;
            if(hold) trs[index]=motion->arm_trs[saved];
            else motion->arm_trs[saved]=trs[index];
        }
        
    }
}

static int build_mesh_bones(const ENT_CACHE* e, RR_PLAYER* p, DWORD now) {
    static int mesh_batch_state;
    if (!PL(e->mesh_h)) return 0;
    int use_cache=(br_get()->show_skeleton || br_get()->cham_on || br_get()->aa_on || br_get()->mb_on) && !p->local;
    MOTION* motion=use_cache ? motion_slot(e->obj) : NULL;
    RR_V3 origin=p->pos;
    if (motion && motion->mesh_valid && motion->mesh_h==e->mesh_h &&
        motion->mesh_head==e->mesh_native[0] && motion->mesh_cham_ready==e->cham_ready &&
        (!e->cham_ready || motion->cham_root==e->cham_native[0]) &&
        motion->mesh_nbones>0 && motion->mesh_nbones<=RR_MAX_BONES &&
        !g_pose_clock_changed && now-motion->mesh_time<4) {
        float dx=origin.x-motion->mesh_origin.x, dy=origin.y-motion->mesh_origin.y, dz=origin.z-motion->mesh_origin.z;
        if (dx*dx+dy*dy+dz*dz<0.25f) {
            memcpy(p->bone, motion->mesh_bone, sizeof(motion->mesh_bone));
            p->pose_sample_at=motion->mesh_time;
            p->nbones=motion->mesh_nbones; p->mesh_bones=1; p->full_rig=motion->mesh_full_rig;
            memcpy(p->bone_group,motion->mesh_group,sizeof(p->bone_group));
            if (p->full_rig) { p->pos=motion->mesh_feet; p->head=motion->mesh_top; }
            reuse_cham_pose(e, motion, p, origin, now);
            return 1;
        }
    }
    if (motion && (motion->mesh_h!=e->mesh_h || motion->mesh_head!=e->mesh_native[0])) {
        motion->mesh_valid=0;
        motion->mesh_cham_valid=0;
        motion->cham_hold_pending=0;
    }
    if (motion && e->cham_ready && motion->cham_root!=e->cham_native[0]) {
        motion->mesh_cham_valid=0;
        motion->cham_hold_pending=0;
    }
    /* +0x10 is the allocated array size; +0x38 is a free-list index and can
     * be smaller than a valid index or -1. Verify each slot's native pointer. */
    uint8_t header[0x28]; int count=0; uint64_t matrices=0,parents=0,pointers=0;
    if (!rr_read(e->mesh_h+0x10,header,sizeof(header))) return 0;
    memcpy(&count,header,4); memcpy(&matrices,header+8,8);
    memcpy(&parents,header+0x10,8); memcpy(&pointers,header+0x20,8);
    if (count <= 0 || count > 2048 || !PL(matrices) || !PL(parents) || !PL(pointers)) return 0;
    int first = e->mesh_span > 0 ? e->mesh_first : 0;
    if (e->mesh_span > 0) {
        if (first < 0 || first >= count || e->mesh_span > count - first) return 0;
        count = e->mesh_span;
    }
    MESH_TRS trs[2048]; int hierarchy[2048]; uint64_t slots[2048]; RR_V3 pt[5];
    RR_RD_REQ reads[] = {
        {matrices + (uint64_t)first * sizeof(trs[0]), count * sizeof(trs[0]), trs},
        {parents + (uint64_t)first * sizeof(hierarchy[0]), count * sizeof(hierarchy[0]), hierarchy},
        {pointers + (uint64_t)first * sizeof(slots[0]), count * sizeof(slots[0]), slots},
    };
    int copied = -1;
    if (mesh_batch_state >= 0 && reads[0].size + reads[1].size + reads[2].size <= 0xF000) {
        copied = rr_read_batch(reads, (int)_countof(reads));
        if (copied >= 0 && copied != _countof(reads)) return 0;
        if (copied >= 0) mesh_batch_state = 1;
        else if (!mesh_batch_state) mesh_batch_state = -1;
    }
    if (copied < 0) for (size_t i = 0; i < _countof(reads); ++i) {
        if (!read_mesh_array(reads[i].addr, reads[i].dst, reads[i].size)) return 0;
    }
    for (int i = 0; i < count; ++i) {
        int parent = hierarchy[i];
        if (parent != -1) hierarchy[i] = parent >= first && parent < first + count ? parent - first : -2;
    }

#ifdef RR_CAPTURE_LOCAL
    RR_CAPTURE_LOCAL(e,trs,first,count,now);
#endif
    filter_arm_branches(e,motion,trs,first,count,now);
    for (int i = 0; i < 5; ++i) {
        int index = e->mesh_idx[i] - first;
        if (index < 0 || index >= count || !PL(e->mesh_native[i]) || slots[index] != e->mesh_native[i]) return 0;
        if (!mesh_point(trs, hierarchy, count, index, &pt[i])) return 0;
        if (fabsf(pt[i].x-p->pos.x)>2 || fabsf(pt[i].y-p->pos.y)>3 || fabsf(pt[i].z-p->pos.z)>2) return 0;
    }
    RR_V3 chain[7] = { pt[4], pt[4], pt[3], pt[2], pt[1], pt[0], pt[0] };
    chain[1].y += p->crouch == 1 ? 0.48f : 0.88f; /* pelvis estimate */
    chain[6].y += 0.10f; /* top of head estimate */
    for (int i = 0; i < 7; ++i) {
        p->bone[i][0]=chain[i].x; p->bone[i][1]=chain[i].y; p->bone[i][2]=chain[i].z;
    }
    p->nbones=7;
    p->full_rig=0;
    p->bone_group[0]=5; p->bone_group[1]=4; p->bone_group[2]=3; p->bone_group[3]=1;
    p->mesh_bones=1;
    p->pose_sample_at=now;
    if (e->cham_ready && !build_cham_skin(e,p,trs,hierarchy,slots,first,count)) {
        p->cham_valid=0; p->nbones=0; p->full_rig=0; p->mesh_bones=0;
        return 0;
    }
    if (p->cham_valid) p->cham_sample_at=now;
    int top_bone=isfinite(p->bone[RR_RIG_M_HEAD_2_JNT][0]) ? RR_RIG_M_HEAD_2_JNT : RR_RIG_M_HEAD_1_JNT;
    RR_V3 top=p->full_rig ? (RR_V3){p->bone[top_bone][0],p->bone[top_bone][1],p->bone[top_bone][2]} : chain[6];
    if (motion) {
        if (p->cham_valid) {
            float hx=origin.x-motion->cham_origin.x, hy=origin.y-motion->cham_origin.y, hz=origin.z-motion->cham_origin.z;
            if (hx*hx+hy*hy+hz*hz>.0225f) motion->cham_hold_pending=0;
            
            
            if (motion->mesh_cham_valid && motion->mesh_valid && motion->mesh_h==e->mesh_h &&
                motion->mesh_head==e->mesh_native[0] && motion->cham_root==e->cham_native[0] &&
                hx*hx+hy*hy+hz*hz<=.0225f &&
                rr_cham_coherence_hold(motion->cham_skin,p->cham_skin,motion->cham_yaw,p->rot_yaw,
                                       now,now-motion->cham_time,&motion->cham_hold_since,&motion->cham_hold_pending)) {
                
                p->cham_valid=0; p->nbones=0; p->full_rig=0; p->mesh_bones=0;
                return 0;
            }
            p->cham_sample_at = now;
            motion->cham_root = e->cham_native[0];
            motion->cham_time = now;
            motion->cham_origin = origin;
            motion->cham_yaw = p->rot_yaw;
            motion->mesh_cham_valid = 1;
            memcpy(motion->cham_skin,p->cham_skin,sizeof(motion->cham_skin));
        }
        motion->mesh_h=e->mesh_h; motion->mesh_head=e->mesh_native[0];
        motion->mesh_time=now; motion->mesh_origin=origin; motion->mesh_cham_ready=e->cham_ready;
        motion->mesh_nbones=p->nbones; motion->mesh_full_rig=p->full_rig;
        memcpy(motion->mesh_group,p->bone_group,sizeof(motion->mesh_group));
        motion->mesh_feet=pt[4]; motion->mesh_top=top;
        memcpy(motion->mesh_bone,p->bone,sizeof(motion->mesh_bone));
        motion->mesh_valid=1;
    }
    if (p->full_rig) { p->pos=pt[4]; p->head=top; }
    return 1;
}

#ifdef RR_PORT_DIAGNOSTICS
static int vehicle_marker_position(const VEH_CACHE* v, const RR_V3* model, RR_V3* out) {
    if (!PL(v->marker_transform) || !PL(v->marker_native) || !PL(v->marker_h) ||
        rr_u64(v->marker_transform+0x10)!=v->marker_native) return 0;
    uint8_t native_fields[12], header[0x28]; uint64_t h=0, matrices=0,parents=0,pointers=0;
    int capacity=0,idx=-1;
    if (!rr_read(v->marker_native+0x28,native_fields,sizeof(native_fields))) return 0;
    memcpy(&h,native_fields,8); memcpy(&idx,native_fields+8,4);
    if (h!=v->marker_h || !rr_read(h+0x10,header,sizeof(header))) return 0;
    memcpy(&capacity,header,4); memcpy(&matrices,header+8,8);
    memcpy(&parents,header+0x10,8); memcpy(&pointers,header+0x20,8);
    if (capacity<1 || capacity>2048 || idx!=v->marker_idx || idx<0 || idx>=capacity ||
        !PL(matrices) || !PL(parents) || !PL(pointers) || rr_u64(pointers+(uint64_t)idx*8)!=v->marker_native) return 0;
    MESH_TRS trs[2048]; int hierarchy[2048]; RR_V3 pos;
    if (!read_mesh_array(matrices,trs,(size_t)capacity*sizeof(trs[0])) ||
        !read_mesh_array(parents,hierarchy,(size_t)capacity*sizeof(hierarchy[0])) ||
        !mesh_point(trs,hierarchy,capacity,idx,&pos)) return 0;
    float x=pos.x-model->x,y=pos.y-model->y,z=pos.z-model->z;
    if (x*x+y*y+z*z>225.0f) return 0;
    *out=pos; return 1;
}

/* Camera. */
#endif
static int read_camera(RR_CAMERA* cam) {
    memset(cam, 0, sizeof(*cam));
    return camera_read_final(g_cam_obj,cam);
}

/* Init. */
/* Diagnostic-only bootstrap: identify the character class from the live
 * UnityEntry roster instead of doing a full class discovery scan. */

int game_init(void) {
    uint32_t size = 0;
    if (!rr_module("GameAssembly.dll", &g_module, &size)) {
        set_status("GameAssembly.dll not found");
        return 0;
    }
    if(game_discovery_active()){
        InterlockedExchange(&g_refresh_requested,1);
        return g_ncache>0;
    }
    runtime_load();
    chain_load("robrun_chain.txt");

    if (!g_cs_ready) { InitializeCriticalSection(&g_cache_cs); g_cs_ready = 1; }
    xf_pool_init();

    /* Try the scene owner's direct links before any heap/class discovery.
     * During menus/loading the worker retries; startup never waits for a VAD
     * walk or a full-memory class scan to finish. */
    ENTRY_ROOTS roots;int n=0;
    if (entry_roots(&roots)) {
        adopt_entry(&roots);
        entry_character_class();
        n=instance_scan(0,0);
    }else{
        ENTRY_ROOTS empty={0};adopt_entry(&empty);
    }
    g_last_scan = GetTickCount();
    runtime_save();

    if (InterlockedCompareExchange(&g_worker_started, 1, 0) == 0) {
        HANDLE worker = CreateThread(NULL, 0, scan_worker, NULL, 0, NULL);
        if (worker) CloseHandle(worker);
        else InterlockedExchange(&g_worker_started, 0);
    }
    set_status("instance scan: %d characters, camera=%s", n,
               camera_near_local(g_cam_obj) == 1 ? "model" : "local");
    return n > 0;
}

int game_discovery_active(void) { return InterlockedCompareExchange(&g_worker_started, 0, 0) != 0; }
void game_request_refresh(void){InterlockedExchange(&g_refresh_requested,1);}

#ifdef RR_PORT_DIAGNOSTICS
int game_is_aiming(void) {
    uint64_t local = 0, world = g_world;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    for (int i = 0; i < g_ncache; ++i) if (g_cache[i].local) { local = g_cache[i].obj; break; }
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    if (!PL(world) || !PL(local) || rr_u64(world) != g_k_world || rr_u64(local) != g_k_char) return 0;
    uint64_t priv = rr_u64(local + 0x10);
    if (!PL(priv) || !class_named(rr_u64(priv), "BattleCharacterPrivateModel")) return 0;
    uint64_t aiming = rr_u64(priv + 0x1F0);
    if (!PL(aiming) || !class_named(rr_u64(aiming), "AimingModel")) return 0;
    uint64_t data = rr_u64(aiming + 0x10);
    if (!PL(data) || !class_named(rr_u64(data), "BoolData")) return 0;
    uint8_t value = 0;
    return rr_read(data + 0x18, &value, 1) && value == 1 && world == g_world;
}

int game_shot_event(void) {
    static __declspec(thread) uint64_t cached_world, cached_local, cached_event;
    static __declspec(thread) DWORD validated_at;
    uint64_t local=0, world=g_world;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    for (int i=0;i<g_ncache;++i) if (g_cache[i].local) { local=g_cache[i].obj; break; }
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);
    if (!PL(world) || !PL(local)) { cached_event=0; return -1; }
    DWORD now=GetTickCount();
    if (!PL(cached_event) || cached_world!=world || cached_local!=local || now-validated_at>=100) {
        cached_event=0;
        if (rr_u64(world)!=g_k_world || rr_u64(local)!=g_k_char) return -1;
        uint64_t priv=rr_u64(local+0x10);
        if (!PL(priv) || !class_named(rr_u64(priv),"BattleCharacterPrivateModel")) return -1;
        uint64_t event=rr_u64(priv+0x18);
        if (!PL(event) || !class_named(rr_u64(event),"EventModel") || world!=g_world) return -1;
        cached_world=world; cached_local=local; cached_event=event; validated_at=now;
    }
    uint8_t invoked=0;
    if (!rr_read(cached_event+0x10,&invoked,1) || invoked>1 || world!=g_world) { cached_event=0; return -1; }
    return invoked ? 1 : 0;
}


#endif
/* Extrapolate the replicated position between observed updates.
 * The sampled build used roughly 50 ms network ticks. Estimate velocity from
 * position changes, then lead by elapsed time within a bounded window. This
 * is an estimate: stops and direction changes can temporarily be predicted
 * incorrectly. A successfully sampled live rig overrides this fallback.
 */
typedef struct { uint64_t key; RR_V3 raw, vel; DWORD changed; } EX_SLOT;
static EX_SLOT g_ex[RR_MAX_PLAYERS];

/* This is an inference, not replicated hidden state. Keep it bounded and
 * world-scoped so a disconnect cannot create a permanent ghost. */
typedef struct {
    int used, id, near_object, seen;
    int object_id, voice_candidate;
    uint64_t identity;
    DWORD last_seen, last_near_check, last_near;
    RR_V3 object_pos;
    RR_V3 object_anchor;
    unsigned relationships;
    char name[RR_NAME_MAX], role[20], weapon[20];
} HIDE_GUESS;
static HIDE_GUESS g_hide_guesses[RR_MAX_PLAYERS];
static uint64_t g_guess_world;

static int update_hide_guesses(RR_PLAYER* out, int count, int max, uint64_t world,
                               const HIDE_OBJECT* objects, int nobjects, DWORD now) {
    if (!world || g_guess_world != world) {
        memset(g_hide_guesses, 0, sizeof(g_hide_guesses));
        g_guess_world = world;
    }
    if (!world) return count;
    int have_local = 0;
    for (int i = 0; i < count; ++i) if (out[i].valid && out[i].local == RR_LOCAL_CONFIRMED) have_local = 1;
    if (!have_local) return count;
    for (int j = 0; j < RR_MAX_PLAYERS; ++j) g_hide_guesses[j].seen = 0;
    for (int i = 0; i < count; ++i) {
        RR_PLAYER* p = &out[i];
        if (!p->valid || p->local || p->is_loot || p->is_vehicle || p->id <= 0) continue;
        HIDE_GUESS* slot = NULL; HIDE_GUESS* free_slot = NULL;
        for (int j = 0; j < RR_MAX_PLAYERS; ++j) {
            HIDE_GUESS* g = &g_hide_guesses[j];
            if (g->used && g->id == p->id) { slot = g; break; }
            if (!free_slot && (!g->used || now - g->last_seen > 60000)) free_slot = g;
        }
        if (!slot) { if (!free_slot) continue; slot = free_slot; memset(slot, 0, sizeof(*slot)); slot->used = 1; slot->id = p->id; }
        slot->seen = 1; slot->last_seen = now; slot->relationships = p->relationships;
        snprintf(slot->name, sizeof(slot->name), "%s", p->name);
        snprintf(slot->role, sizeof(slot->role), "%s", p->role);
        snprintf(slot->weapon, sizeof(slot->weapon), "%s", p->weapon);
        if (p->hidden_in_object || p->inveh) { slot->near_object = 0; continue; }
        if (!slot->last_near_check || now - slot->last_near_check >= 200) {
            slot->last_near_check = now; slot->near_object = 0; float closest = 4.0f;
            for (int j = 0; j < nobjects; ++j) {
                RR_V3 interaction=objects[j].has_interaction?objects[j].anchor:objects[j].pos;
                float dx = p->pos.x - interaction.x, dz = p->pos.z - interaction.z;
                float dy = fabsf(p->pos.y - objects[j].pos.y), d2 = dx*dx + dz*dz;
                if (dy <= 2.5f && d2 <= closest) {
                    closest = d2; slot->near_object = 1; slot->object_pos = objects[j].pos;
                    slot->object_id=objects[j].id;slot->object_anchor=objects[j].anchor;
                }
            }
            if (slot->near_object) slot->last_near = now;
        }
    }
    for (int j = 0; j < RR_MAX_PLAYERS; ++j) {
        HIDE_GUESS* g = &g_hide_guesses[j];
        if (!g->used || g->seen) continue;
        DWORD age = now - g->last_seen;
        if (age > 60000) { memset(g, 0, sizeof(*g)); continue; }
        if (age < 700 || !g->near_object || g->last_seen - g->last_near > 1000 || count >= max) continue;
        int still_present=0;
        for(int o=0;o<nobjects;++o)if(objects[o].id==g->object_id){still_present=1;break;}
        if(!still_present)continue;
        RR_PLAYER* p = &out[count++]; memset(p, 0, sizeof(*p));
        p->health = -1;
        p->valid = 1; p->id = g->id; p->relationships = g->relationships;
        p->hidden_in_object = 2; p->pos=g->object_pos;p->head=g->object_anchor;
        snprintf(p->name, sizeof(p->name), "%s", g->name);
        snprintf(p->role, sizeof(p->role), "%s", g->role);
        snprintf(p->weapon, sizeof(p->weapon), "%s", g->weapon);
    }
    return count;
}

/* Slot membership survives streamed-out character models. Account identity
 * prevents a recycled slot from inheriting the previous player's guess. */
static int apply_hide_signals(RR_PLAYER* out,int count,int max,uint64_t world,
                              const RR_HIDE_SLOT* slots,int nslots,int slots_known,
                              const HIDE_OBJECT* objects,int nobjects) {
    if(g_guess_world!=world){memset(g_hide_guesses,0,sizeof(g_hide_guesses));g_guess_world=world;}
    if(!slots_known)return count;
    int local_id=-1;
    for(int i=0;i<count;++i)if(out[i].valid&&out[i].local==RR_LOCAL_CONFIRMED)local_id=out[i].id;
    for(int j=0;j<RR_MAX_PLAYERS;++j) {
        HIDE_GUESS* g=&g_hide_guesses[j];if(!g->used)continue;
        const RR_HIDE_SLOT* slot=NULL;
        for(int s=0;s<nslots;++s)if(slots[s].id==g->id){slot=&slots[s];break;}
        if(!slot||(g->identity&&slot->identity&&g->identity!=slot->identity)) {memset(g,0,sizeof(*g));continue;}
        if(slot->identity)g->identity=slot->identity;
        /* A default -1 alone has not been validated as an absence signal.
           Only clear a voice candidate after observing its positive->-1. */
        if(g->voice_candidate&&slot->voice_known&&slot->voice_hide_id==-1) {
            g->near_object=0;g->voice_candidate=0;
        }
    }
    if(local_id<0)return count;
    for(int s=0;s<nslots;++s) {
        const RR_HIDE_SLOT* slot=&slots[s];
        if(slot->id==local_id||!slot->voice_known||slot->voice_hide_id<0)continue;
        const HIDE_OBJECT* object=NULL;
        for(int o=0;o<nobjects;++o)if(objects[o].id==slot->voice_hide_id){object=&objects[o];break;}
        if(!object)continue;
        int confirmed=object->occupant_known&&object->occupant==slot->id;
        if(object->occupant_known&&object->occupant>=0&&!confirmed)continue;
        RR_PLAYER* p=NULL;
        for(int i=0;i<count;++i)if(out[i].valid&&!out[i].is_vehicle&&!out[i].is_loot&&out[i].id==slot->id){p=&out[i];break;}
        HIDE_GUESS* history=NULL;
        for(int j=0;j<RR_MAX_PLAYERS;++j)if(g_hide_guesses[j].used&&g_hide_guesses[j].id==slot->id){history=&g_hide_guesses[j];break;}
        if(p&&(p->hidden_in_object==1||!confirmed)) {
            if(p->hidden_in_object==2&&history){history->voice_candidate=1;history->identity=slot->identity;}
            continue;
        }
        if(!p) {
            if(count>=max)continue;
            p=&out[count++];memset(p,0,sizeof(*p));p->id=slot->id;p->health=-1;p->armor=-1;p->crouch=-1;
            if(history) {
                p->relationships=history->relationships;
                snprintf(p->role,sizeof(p->role),"%s",history->role);
                snprintf(p->weapon,sizeof(p->weapon),"%s",history->weapon);
            }
            snprintf(p->name,sizeof(p->name),"%s",slot->name);
        }
        p->valid=1;p->hidden_in_object=confirmed?1:2;p->pos=object->pos;p->head=object->anchor;
        p->cham_valid=0;p->nbones=0;p->mesh_bones=0;p->full_rig=0;
        if(history){history->voice_candidate=1;history->identity=slot->identity;}
    }
    return count;
}

static int snapshot_read(RR_PLAYER* out, int max, RR_CAMERA* cam) {
    if (!out || max <= 0) return 0;
    BR_Config* cfg = br_get();
    LONG ex_n = 0;   /* markers led past the simulated tick this pass */

    /* Published snapshot: copied under the lock so the scan worker can swap in
     * a new roster without the read thread ever seeing a half-written entry. */
    static ENT_CACHE snap[RR_MAX_PLAYERS];
    static VEH_CACHE vsnap[RR_MAX_VEHICLES];
    static LOOT_CACHE lsnap[2 * RR_MAX_LOOT + RR_MAX_WORLD_MARKERS];
    static HIDE_OBJECT hide_snap[RR_MAX_HIDE_OBJECTS];
    static RR_HIDE_SLOT hide_slots[RR_MAX_PLAYERS];
    int nl = 0;
    if (g_cs_ready) EnterCriticalSection(&g_cache_cs);
    int n = g_ncache < max ? g_ncache : max;
    if (n > 0) memcpy(snap, g_cache, sizeof(ENT_CACHE) * (size_t)n);
    uint64_t vehicle_world = g_world;
    unsigned vehicle_generation = g_vehicle_generation;
    int want_vehicles = cfg->vehicle_chams || cfg->show_vehicle_markers;
#ifdef RR_PORT_DIAGNOSTICS
    want_vehicles |= cfg->show_vehicles;
#endif
    int nv = want_vehicles && g_vehicle_world == vehicle_world ? g_nvehicles : 0;
    if (nv > 0) memcpy(vsnap, g_vehicles, sizeof(VEH_CACHE) * (size_t)nv);
    uint64_t loot_world = g_world;
    DWORD now = GetTickCount();
    int hide_fresh=g_hide_world==g_world&&now-g_hide_stamp<1500;
    int nhide = hide_fresh ? g_nhide_objects : 0;
    if (nhide > 0) memcpy(hide_snap, g_hide_objects, sizeof(hide_snap[0]) * (size_t)nhide);
    int hide_slots_known=hide_fresh&&g_hide_snapshot.slots_known;
    int nhide_slots=hide_slots_known?g_hide_snapshot.nslots:0;
    if(nhide_slots>0)memcpy(hide_slots,g_hide_snapshot.slots,sizeof(hide_slots[0])*(size_t)nhide_slots);
    const int loot_enabled[] = { cfg->show_loot, cfg->show_loot_nodes };
    for (int slot = 0; slot < 2; ++slot) {
        if (!loot_enabled[slot] || g_loot_world[slot] != loot_world || now - g_loot_stamp[slot] >= 5000) continue;
        int count = g_nloot[slot];
        memcpy(lsnap + nl, g_loot[slot], sizeof(LOOT_CACHE) * (size_t)count);
        nl += count;
    }
    if (g_markers_world == loot_world && now - g_markers_stamp < 5000) {
        memcpy(lsnap + nl, g_world_markers, sizeof(LOOT_CACHE) * (size_t)g_nworld_markers);
        nl += g_nworld_markers;
    }
    if (g_cs_ready) LeaveCriticalSection(&g_cache_cs);

    RR_CAMERA camv;
    memset(&camv, 0, sizeof(camv));

    DWORD tnow = GetTickCount();
    DWORD pose_now = timeGetTime();

    const ENT_CACHE* local = NULL;
    for (int i = 0; i < n; ++i) {
        if (snap[i].local) { local = &snap[i]; break; }
    }
    int local_is_police = local && strcmp(local->role, "cop") == 0;
    const char* local_clan = local ? local->clan_tag : "";

    /* Refresh social data independently of stance/rig/life state. Identity
       changes force a refresh; the normal path has ten refreshes/s. */
    static struct {
        uint64_t world,model,entities;DWORD at;int count;
        RR_SOCIAL_SUBJECT subjects[RR_MAX_PLAYERS];unsigned flags[RR_MAX_PLAYERS];
    } social;
    RR_SOCIAL_SUBJECT subjects[RR_MAX_PLAYERS];memset(subjects,0,sizeof(subjects));
    for(int i=0;i<n;++i){
        subjects[i].entity=snap[i].id;subjects[i].local=snap[i].local;
        subjects[i].slot=snap[i].roster_slot;subjects[i].public_id=snap[i].public_id;
    }
    uint64_t model=g_battle_model;
    if(!u_is(model,"BattleModel")&&PL(g_views_updater))model=rr_u64(g_views_updater+RR_OFF_VIEWS_MODEL);
    if(social.world!=g_world||social.model!=model||social.entities!=g_battle||social.count!=n||
       !social.at||tnow-social.at>=100||memcmp(social.subjects,subjects,(size_t)n*sizeof(subjects[0]))){
        memset(social.flags,0,sizeof(social.flags));
        rr_social_read(model,g_battle,g_world,subjects,n,social.flags);
        social.world=g_world;social.model=model;social.entities=g_battle;social.at=tnow;social.count=n;
        memcpy(social.subjects,subjects,(size_t)n*sizeof(subjects[0]));
    }

    int written = 0;
    for (int i = 0; i < n && written < max; i++) {
        float f[6] = {0};
        if (snap[i].hidden_in_object) {
            f[0] = snap[i].hidden_pos.x; f[1] = snap[i].hidden_pos.y; f[2] = snap[i].hidden_pos.z;
        } else if (!rr_read(snap[i].tr + RR_OFF_CTM_X, f, TR_READ_LEN)) continue;
        if (!isfinite(f[0]) || !isfinite(f[1]) || !isfinite(f[2])) continue;
        if (fabsf(f[0]) > 500000.0f || fabsf(f[1]) > 500000.0f || fabsf(f[2]) > 500000.0f) continue;

        /* velocity from the previous sample, smoothed; resets on teleports */
        MOTION* m = motion_slot(snap[i].obj);
        m->t = tnow;
        m->ok = 1;
        RR_V3 sampled_pos = { f[0], f[1], f[2] };

        RR_PLAYER* p = &out[written];
        memset(p, 0, sizeof(*p));
        p->addr = snap[i].obj;
        p->pose_sample_at=pose_now;
        p->id = snap[i].id;
        /* Replication advances at 20 Hz; bound these state queries to 40 Hz
           per character, independently of pose/render sampling. */
        if(!m->life_at||pose_now-m->life_at>=25||m->life_dead_ref!=snap[i].dead_data||
           m->life_phase_ref!=snap[i].knock_phase_data||m->life_end_ref!=snap[i].knock_end_data){
            read_character_life(snap+i,&m->life_dead,&m->life_downed);m->life_at=pose_now;
            m->life_dead_ref=snap[i].dead_data;m->life_phase_ref=snap[i].knock_phase_data;
            m->life_end_ref=snap[i].knock_end_data;
        }
        p->dead=m->life_dead;p->downed=m->life_downed;
        if (snap[i].cham_ready) p->cham_rig = snap[i].cham_native[0];
        p->health = -1;
        if (cfg->show_health) {
            uint64_t data = rr_u64(snap[i].obj + RR_OFF_CHAR_DATA);
            uint64_t private_data = PL(data) ? rr_u64(data + RR_OFF_DATA_PRIVATE) : 0;
            if (u_is(private_data, "BattleCharacterPrivateData")) {
                uint64_t health = rr_u64(private_data + RR_OFF_PRIVATE_HEALTH); int32_t value = -1;
                if (u_is(health, "IntData") && rr_read(health + RR_OFF_PRIM_VALUE, &value, sizeof value) &&
                    value >= 0 && value <= 10000) p->health = value;
            }
        }
        p->armor = snap[i].armor;
        p->crouch = snap[i].crouch;
        p->local = snap[i].local;
        p->hidden_in_object = snap[i].hidden_in_object;
        if (!p->local) {
            p->relationships|=social.flags[i];
            if (local_clan[0] && strcmp(local_clan, snap[i].clan_tag) == 0)
                p->relationships |= RR_REL_CLAN;
            if (local_is_police && strcmp(snap[i].role, "cop") == 0)
                p->relationships |= RR_REL_POLICE;
        }
        p->inveh = snap[i].inveh;
        p->vehicle_id = snap[i].vehicle_id;
        snprintf(p->veh, sizeof(p->veh), "%s", snap[i].veh);
        snprintf(p->role, sizeof(p->role), "%s", snap[i].role);
        snprintf(p->weapon, sizeof(p->weapon), "%s", snap[i].weapon);
        snprintf(p->name, sizeof(p->name), "%s", snap[i].name);
        p->pos.x = f[0]; p->pos.y = f[1]; p->pos.z = f[2];
        p->rot_yaw = f[4];
        p->head = p->pos;
        p->head.y += (snap[i].crouch == 1) ? 1.05f : 1.75f;
        if(p->hidden_in_object)p->head=snap[i].hidden_anchor;

        /* Lead the replicated transform to the present. This runs before the
         * mesh override below, so a character whose rig was read successfully
         * keeps its rendered pose and is left untouched - only the markers
         * that actually fall back to the 20 Hz transform are corrected. */
        if (!p->hidden_in_object) {
            EX_SLOT* s = &g_ex[i];
            if (s->key != snap[i].obj) {
                s->key = snap[i].obj;
                s->raw = p->pos;
                s->vel = (RR_V3){0.0f, 0.0f, 0.0f};
                s->changed = pose_now;
            } else {
                if (p->pos.x != s->raw.x || p->pos.y != s->raw.y || p->pos.z != s->raw.z) {
                    DWORD dt = pose_now - s->changed;
                    if (dt >= 8 && dt <= 250) {
                        s->vel.x = (p->pos.x - s->raw.x) * 1000.0f / (float)dt;
                        s->vel.y = (p->pos.y - s->raw.y) * 1000.0f / (float)dt;
                        s->vel.z = (p->pos.z - s->raw.z) * 1000.0f / (float)dt;
                    } else {
                        s->vel = (RR_V3){0.0f, 0.0f, 0.0f};
                    }
                    s->raw = p->pos;
                    s->changed = pose_now;
                }
                DWORD lead = pose_now - s->changed;
                float speed = sqrtf(s->vel.x * s->vel.x + s->vel.z * s->vel.z);
                if (lead >= 4 && lead <= 70 && speed >= 0.3f && speed <= 20.0f) {
                    float lead_s = (float)lead * 0.001f;
                    p->pos.x += s->vel.x * lead_s;
                    p->pos.y += s->vel.y * lead_s;
                    p->pos.z += s->vel.z * lead_s;
                    p->head = p->pos;
                    p->head.y += (snap[i].crouch == 1) ? 1.05f : 1.75f;
                    ++ex_n;
                }
            }
        }

        if (!p->hidden_in_object && (cfg->show_skeleton || cfg->aa_on || cfg->mb_on) && snap[i].skel) {
            int nb = build_bones(snap[i].skel, f[4], p->pos.x, p->pos.y, p->pos.z, p->bone);
            p->nbones = (nb > 0 && nb <= RR_MAX_BONES) ? nb : 0;
            if (p->nbones) memcpy(p->bone_group, g_skelcfg.group, sizeof(p->bone_group));
        }
        int mesh_ok=0;
        if (!p->hidden_in_object && (cfg->enabled || cfg->aa_on || cfg->mb_on) && snap[i].mesh_h &&
            (!p->inveh || cfg->cham_on || cfg->aa_on || cfg->mb_on)) {
            /* A malformed or recycled rig must not suppress every ESP marker. */
            
            __try { mesh_ok=build_mesh_bones(&snap[i],p,pose_now); }
            __except (EXCEPTION_EXECUTE_HANDLER) { mesh_ok=0; p->cham_valid=0; }
            
        }
        
        if (!mesh_ok && !p->hidden_in_object && !p->local &&
            (cfg->show_skeleton || cfg->cham_on || cfg->aa_on || cfg->mb_on)) {
            mesh_ok = reuse_mesh_pose(&snap[i], m, p, sampled_pos, pose_now);
            
        }
        if (mesh_ok && !p->full_rig) {
            /* Anchor markers to the resolved rig for standing and seated players.
             * This keeps the head marker aligned with the displayed body instead of a
             * fixed-height estimate. build_mesh_bones() validates the pose before use.
             */
            p->pos.x=p->bone[0][0]; p->pos.y=p->bone[0][1]; p->pos.z=p->bone[0][2];
            p->head.x=p->bone[6][0]; p->head.y=p->bone[6][1]; p->head.z=p->bone[6][2];
        }
        /* Retain the last rendered pose through a brief read gap. */
        if (!p->hidden_in_object && (cfg->cham_on || cfg->aa_on || cfg->mb_on) && !p->local && !p->cham_valid) {
            reuse_cham_pose(&snap[i], m, p, sampled_pos, pose_now);
            
        }
        p->valid = 1;
        written++;
    }

    written=apply_hide_signals(out,written,max,vehicle_world,hide_slots,nhide_slots,hide_slots_known,hide_snap,nhide);
    written = update_hide_guesses(out, written, max, vehicle_world, hide_snap, nhide, tnow);
    /* New inference slots are created by update_hide_guesses; associate their
       current account before they can survive a disconnect or slot reuse. */
    written=apply_hide_signals(out,written,max,vehicle_world,hide_slots,nhide_slots,hide_slots_known,hide_snap,nhide);
    for(int i=0;i<written;++i)if(out[i].hidden_in_object) {
        float dx=out[i].pos.x-camv.pos.x,dy=out[i].pos.y-camv.pos.y,dz=out[i].pos.z-camv.pos.z;
        out[i].dist=sqrtf(dx*dx+dy*dy+dz*dz);
    }

    const VEH_CHAM_POSE* poses = cfg->vehicle_chams && !cfg->cham_native && nv > 0 && vehicle_world == g_world
        ? sample_vehicle_poses(vsnap, nv, vehicle_generation, GetTickCount()) : NULL;
    for (int i = 0; i < nv && written < max && vehicle_world == g_world; ++i) {
        const VEH_CACHE* vehicle = &vsnap[i];
        RR_V3 pos;
        int cham_ok = poses && poses[i].valid;
        if (cham_ok) pos = (RR_V3){poses[i].matrix[3], poses[i].matrix[7], poses[i].matrix[11]};
        int marker_ok = 0;
#ifdef RR_PORT_DIAGNOSTICS
        if (!cham_ok && cfg->show_vehicles) {
            uint8_t head[0x18]; uint64_t klass; int32_t id;
            if (!rr_read(vehicle->obj, head, sizeof(head))) continue;
            memcpy(&klass, head, 8); memcpy(&id, head + 0x10, 4);
            if (klass != vehicle->klass || id != vehicle->id) continue;
            if (!rr_read(vehicle->tr + 0x38, &pos, sizeof(pos)) ||
                !(fabsf(pos.x) <= 500000 && fabsf(pos.y) <= 500000 && fabsf(pos.z) <= 500000)) continue;
            RR_V3 rendered;
            marker_ok = vehicle_marker_position(vehicle, &pos, &rendered);
            if (marker_ok) pos = rendered;
        } else
#endif
        if (!cham_ok && (cfg->show_vehicle_markers||(cfg->cham_native&&cfg->vehicle_chams))) {
            uint8_t head[0x18]; uint64_t klass; int32_t id;
            if (!rr_read(vehicle->obj, head, sizeof head)) continue;
            memcpy(&klass, head, 8); memcpy(&id, head + 0x10, 4);
            if (klass != vehicle->klass || id != vehicle->id ||
                !rr_read(vehicle->tr + 0x38, &pos, sizeof pos) ||
                !isfinite(pos.x) || !isfinite(pos.y) || !isfinite(pos.z) ||
                fabsf(pos.x) > 500000 || fabsf(pos.y) > 500000 || fabsf(pos.z) > 500000) continue;
        } else if (!cham_ok) continue;
        RR_PLAYER* p = &out[written++];
        memset(p, 0, sizeof(*p));
        p->valid = 1; p->is_vehicle = vehicle->kind + 1; p->id = vehicle->id; p->addr = vehicle->obj;
        p->pos = p->head = pos;
        p->occupants=vehicle->occupants; p->occupants_known=vehicle->occupants_known; p->vehicle_rendered=marker_ok;
        p->vehicle_cham_valid = cham_ok;
        if (cham_ok) memcpy(p->vehicle_pose, poses[i].matrix, sizeof(p->vehicle_pose));
        snprintf(p->name, sizeof(p->name), "%s", vehicle->name);
        snprintf(p->role, sizeof(p->role), "%s", vehicle->role);
    }

#ifdef RR_PORT_DIAGNOSTICS
    /* Occupancy is partial: only characters present in the current roster can
     * be counted. An absent count does not imply the vehicle is empty. */
    for (int i = 0; i < written; ++i) if (out[i].is_vehicle && !out[i].occupants_known)
        for (int j = 0; j < written; ++j)
            if (!out[j].is_vehicle && !out[j].is_loot && out[j].inveh && out[j].vehicle_id == out[i].id)
                ++out[i].occupants;

#endif
    if (loot_world == g_world) for (int i = 0; i < nl && written < max; ++i) {
        const LOOT_CACHE* loot = &lsnap[i];
        RR_PLAYER* p = &out[written++];
        memset(p, 0, sizeof(*p));
        p->valid = 1;
        p->is_loot = loot->kind;
        p->loot_rarity = loot->rarity;
        p->loot_type_key = loot->type_key;
        p->id = loot->id;
        p->pos = p->head = loot->pos;
        snprintf(p->name, sizeof(p->name), "%s", loot->name);
    }
    InterlockedExchange(&g_ex_count, ex_n);
    /* Sample the camera after entity reads so turning the view does not wait
     * behind the whole player/skeleton update. */
    int cam_ok = read_camera(&camv);
    if (cam) *cam = camv;
    if (cam_ok) for (int i = 0; i < written; ++i) {
        float dx = out[i].pos.x - camv.pos.x, dy = out[i].pos.y - camv.pos.y, dz = out[i].pos.z - camv.pos.z;
        out[i].dist = sqrtf(dx * dx + dy * dy + dz * dz);
    }

    int have_local = 0;
    for (int i = 0; i < written; i++) if (out[i].local) have_local = 1;
    if (!have_local) {
        int best = -1; float best_d = 1e30f;
        for (int i = 0; i < written; i++)
            if (!out[i].is_vehicle && !out[i].is_loot && out[i].dist > 0.0f && out[i].dist < best_d) { best_d = out[i].dist; best = i; }
        if (best >= 0 && best_d < 10.0f) out[best].local = RR_LOCAL_ESTIMATED;
    }
    return written;
}
typedef struct {
    uint64_t world, model;
    int period;
    int64_t server, simulated, player;
} FRAME_CLOCK;

static int read_frame_clock(FRAME_CLOCK* clock) {
    memset(clock, 0, sizeof(*clock));
    uint64_t world = (uint64_t)InterlockedCompareExchange64(&g_time_world, 0, 0);
    uint64_t model = (uint64_t)InterlockedCompareExchange64(&g_time_model, 0, 0);
    if (!world || world != g_world || !u_is(model, "TimeModel")) return 0;
    unsigned char fields[0x68];
    if (!rr_read(model + 0x10, fields, sizeof(fields))) return 0;
    uint64_t simulated, player;
    memcpy(&clock->period, fields, 4);
    memcpy(&simulated, fields + 0x50, 8);
    memcpy(&player, fields + 0x58, 8);
    memcpy(&clock->server, fields + 0x60, 8);
    if (clock->period < 1 || clock->period > 1000 ||
        !u_is(simulated, "SetNow") || !u_is(player, "SetNow") ||
        !rr_read(simulated + 0x10, &clock->simulated, 8) ||
        !rr_read(player + 0x10, &clock->player, 8) || world != g_world) return 0;
    clock->world = world;
    clock->model = model;
    InterlockedExchange(&g_tick_period, clock->period);
    return 1;
}

static int frame_clock_changed(const FRAME_CLOCK* a, const FRAME_CLOCK* b) {
    return a->world != b->world || a->model != b->model || a->period != b->period ||
           a->server != b->server || a->simulated != b->simulated || a->player != b->player;
}

/* Resolve initialized IL2CPP static fields from a supported native accessor.
   Every RIP-relative candidate must identify the expected runtime class. */
static uint64_t armor_static(uint32_t rva,const char* name){
    unsigned char code[160];if(!rr_read(g_module+rva,code,sizeof(code)))return 0;
    for(int i=0;i+7<sizeof(code);++i)if(code[i]==0x48&&code[i+1]==0x8b&&(code[i+2]&0xc7)==5){
        int32_t displacement;memcpy(&displacement,code+i+3,4);
        uint64_t klass=rr_u64(g_module+rva+i+7+displacement);
        if(rr_al_class(klass,name))return rr_u64(klass+U_CLASS_STATIC);
    }
    return 0;
}
static int armor_wear_limit(uint64_t item,int* maximum){
    unsigned char has=255;int limit=0;
    if(!u_is(item,"InventoryItemDescription")||!rr_read(item+0x94,&has,1)||has>1||
       !rr_read(item+0x90,&limit,4)||limit<0||(has&&!limit))return 0;
    *maximum=has?limit:0;return 1;
}
static int armor_native_body(uint32_t rva,const unsigned char* expected,size_t size){
    unsigned char body[512];
    for(size_t at=0;at<size;){size_t count=size-at;if(count>sizeof(body))count=sizeof(body);
        if(!rr_read(g_module+rva+at,body,count)||memcmp(body,expected+at,count))return 0;at+=count;}
    return 1;
}
static int armor_prepare_move(uint64_t character,uint64_t equipped_slot,int index,RR_INPUT_USE* use){
    static uint32_t guarded_pid;static uint64_t guarded_module;
    if(guarded_pid!=g_rr_pid||guarded_module!=g_module){
        if(!armor_native_body(RR_ARMOR_CHECK_RVA,rr_armor_check_body,sizeof(rr_armor_check_body))||
           !armor_native_body(RR_ARMOR_BOX_RVA,rr_armor_box_body,sizeof(rr_armor_box_body))||
           !armor_native_body(RR_ARMOR_SET_RVA,rr_armor_set_body,sizeof(rr_armor_set_body)))return 0;
        guarded_pid=g_rr_pid;guarded_module=g_module;
    }
    uint64_t entities=rr_u64(g_battle_model+0x90),player=rr_u64(entities+0xd0),client=rr_u64(player+0x18);
    uint64_t intention=rr_u64(client+0x1b0),models=rr_u64(g_battle_model+0x180),move=rr_u64(models+0x30);
    if(!u_is(g_battle_model,"BattleModel")||!u_is(entities,"BattleEntitiesModel")||!u_is(player,"PlayerEntityModel")||
       rr_u64(player+0x20)!=character||!u_is(client,"PlayerClientModel")||!u_is(intention,"InventoryIntention")||
       rr_u64(intention+0x18)!=character||!u_is(models,"InventoryModels")||!u_is(move,"ItemMoveModel"))return 0;
    uint64_t contexts=rr_u64(client+0x138),count=0;
    if(!PL(contexts)||!rr_read(contexts+U_ARR_LEN,&count,8)||count>RR_AL_CELLS||index<0||(uint64_t)index>=count)return 0;
    uint64_t from=rr_u64(contexts+U_ARR_DATA+(uint64_t)index*8),source_slot=rr_u64(from+0x18);
    if(!u_is(from,"InventoryItemMoveContext")||!u_is(source_slot,"InventorySlotModel")||
       rr_u64(source_slot+0x10)!=use->armor_source||rr_u64(from+0x10)!=rr_u64(intention+0x50))return 0;
    contexts=rr_u64(client+0x128);count=0;uint64_t to=0;
    if(!PL(contexts)||!rr_read(contexts+U_ARR_LEN,&count,8)||count>16)return 0;
    for(uint64_t i=0;i<count;++i){uint64_t candidate=rr_u64(contexts+U_ARR_DATA+i*8);
        if(u_is(candidate,"EquipItemMoveContext")&&rr_u64(candidate+0x18)==equipped_slot){to=candidate;break;}}
    unsigned char ref[7];int32_t displacement=0;
    if(!to||!rr_read(g_module+RR_NATIVE_MOVE_CLASS_REF,ref,7)||ref[0]!=0x48||ref[1]!=0x8b||ref[2]!=0x0d)return 0;
    memcpy(&displacement,ref+3,4);uint64_t klass=rr_u64(g_module+RR_NATIVE_MOVE_CLASS_REF+7+displacement);
    if(!rr_al_class(klass,"MoveItemAction"))return 0;
    use->command=g_module+RR_ARMOR_CHECK_RVA;use->armor_action=intention;use->armor_source=from;use->armor_target=to;
    use->armor_move=move;use->armor_box=g_module+RR_ARMOR_BOX_RVA;use->armor_class=klass;use->armor_set=g_module+RR_ARMOR_SET_RVA;
    return 1;
}
int game_autoarmor_scan(const RR_PLAYER* local,RR_ARMOR_SCAN* out){
    if(!out)return 0;memset(out,0,sizeof(*out));
    uint64_t world=g_world,character=local?local->addr:0;
    if(!local||!local->valid||local->local!=RR_LOCAL_CONFIRMED||!u_is(character,"BattleCharacterModel")||!u_is(world,"WorldEntitiesModel"))return 0;
    uint64_t priv=rr_u64(character+0x10),armor=rr_u64(priv+0x178),slot=rr_u64(armor+0x18);
    uint64_t item_model=rr_u64(slot+0x18),item_data=rr_u64(item_model+0x10);
    uint64_t durability=rr_u64(slot+0x20),durability_data=rr_u64(durability+0x10);
    uint64_t ammo=rr_u64(armor+0x20),ammo_data=rr_u64(ammo+0x10);
    if(!u_is(priv,"BattleCharacterPrivateModel")||!u_is(armor,"ArmorModel")||!u_is(slot,"EquipSlotModel")||
       !u_is(item_model,"EquipItemModel")||!u_is(item_data,"ReferenceData`1")||!u_is(durability,"EquipDurabilityModel")||
       !u_is(durability_data,"IntData")||!u_is(ammo,"BattleCharacterAmmoModel")||!u_is(ammo_data,"IntData")||
       !rr_read(item_data+0x18,&out->equipped,8)||!rr_read(durability_data+0x18,&out->durability,4)||
       !rr_read(ammo_data+0x18,&out->amount,4)||out->durability<0||out->amount<0)return 0;
    if(out->equipped&&!armor_wear_limit(out->equipped,&out->max_durability))return 0;
    out->use.armor_target=rr_u64(armor+0x10);
    if(!u_is(out->use.armor_target,"EquipSlotDescription")||rr_u64(slot+0x10)!=out->use.armor_target)return 0;
    FRAME_CLOCK clock;if(!read_frame_clock(&clock))return 0;
    uint64_t data=rr_u64(character+RR_OFF_CHAR_DATA),private_data=rr_u64(data+RR_OFF_AL_PRIVATE_DATA);
    uint64_t use_ts=rr_u64(private_data+0x100),process=rr_u64(character+RR_OFF_AL_PROLONGED),end=rr_u64(process+0x18);
    int64_t use_end=0,process_end=0;
    if(!rr_read(use_ts+0x18,&use_end,8)||!u_is(process,"ProlongedInteractionModel")||!rr_read(end+0x18,&process_end,8))return 0;
    out->busy=use_end>clock.player||process_end>clock.player;
    out->world=world;out->character=character;
    if(out->equipped&&rr_armor_usable(out->amount,out->durability,out->max_durability)){out->valid=1;return 1;}
    RR_AL_INVENTORY inventory;if(!rr_al_inventory(g_module,character,&inventory))return 0;
    uint64_t sf=armor_static(RR_NATIVE_INVENTORY_SLOT_GET,"InventorySlotDescription"),array=0;int count=0;
    if(!PL(sf)||!rr_al_list(rr_u64(sf),&array,&count,4096))return 0;
    for(int i=0;i<inventory.count;++i){
        const RR_AL_SLOT* s=&inventory.slot[i];char name[64];
        if(!s->item||!s->payload||!u_string(rr_u64(s->item+0x10),name,sizeof(name)))continue;
        if(strcmp(name,"vest1_m1")&&strcmp(name,"vest2_m1")&&strcmp(name,"vest3_m1")&&strcmp(name,"vest4_m1")&&strcmp(name,"vest5_m1"))continue;
        int maximum=0;if(!armor_wear_limit(s->item,&maximum)||!rr_armor_usable(s->payload,s->durability,maximum))continue;
        if(i>=count)return 0;
        out->use.armor_source=rr_u64(array+U_ARR_DATA+(uint64_t)i*8);
        if(!u_is(out->use.armor_source,"InventorySlotDescription")||rr_i32(out->use.armor_source+0x18)!=i)return 0;
        out->candidate=s->item;out->slot=i;out->raw=s->raw;break;
    }
    if(out->candidate){
        if(!armor_prepare_move(character,slot,out->slot,&out->use))return 0;
        if(rr_u64(out->use.armor_move+0x10))out->busy=1;
    }
    if(world!=g_world||rr_u64(character+0x10)!=priv||rr_u64(item_data+0x18)!=out->equipped||
       rr_i32(ammo_data+0x18)!=out->amount||rr_i32(durability_data+0x18)!=out->durability)return 0;
    out->valid=1;return 1;
}

#include "rr_skin_runtime.h"

int game_autoloot_scan(const RR_PLAYER* local,int range_cm,RR_AL_SCAN* out){
    if(!out)return 0;memset(out,0,sizeof(*out));
    uint64_t world=g_world,character=local?local->addr:0;
    if(!local||local->local!=RR_LOCAL_CONFIRMED||!local->valid||range_cm<50||range_cm>250||
       !u_is(world,"WorldEntitiesModel")||!u_is(character,"BattleCharacterModel")||!PL(g_module))return 0;
    out->world=world;out->character=character;
    FRAME_CLOCK clock;uint64_t process=rr_u64(character+RR_OFF_AL_PROLONGED);
    uint64_t end=u_is(process,"ProlongedInteractionModel")?rr_u64(process+0x18):0;
    int64_t end_ts=0;
    if(!PL(end)||!rr_read(end+0x18,&end_ts,8)||!read_frame_clock(&clock))return 0;
    out->busy=end_ts>clock.player;out->busy_id=-1;
    if(out->busy){uint64_t id=rr_u64(process+RR_OFF_AL_PROCESS_ID);
        if((!u_is(id,"IntData")&&!u_is(id,"BattleEntityIdData"))||!rr_read(id+0x18,&out->busy_id,4))return 0;}
    if(!rr_al_inventory(g_module,character,&out->inventory))return 0;
    out->items=rr_al_read_items(g_module,world,local->pos,range_cm,&out->inventory,loot_delegate_value,out->item);
    if(out->items<0||world!=g_world||!u_is(world,"WorldEntitiesModel")||rr_u64(character+RR_OFF_CHAR_PRIVATE)==0)return 0;
    out->valid=1;return 1;
}

int game_snapshot(RR_PLAYER* out, int max, RR_CAMERA* cam) {
    LONG generation=InterlockedCompareExchange(&g_scene_generation,0,0);
    if(generation&1){if(cam)memset(cam,0,sizeof(*cam));return 0;}
    static FRAME_CLOCK previous;
    FRAME_CLOCK before, after;
    int have_clock = read_frame_clock(&before);
    g_pose_clock_changed = have_clock && frame_clock_changed(&before, &previous);
    int count = snapshot_read(out, max, cam);
    /* A boundary can split entity and camera reads. Retry once with fresh rigs.
       The external reader cannot make Unity's transform writes atomic. */
    if (have_clock && read_frame_clock(&after)) {
        if (frame_clock_changed(&before, &after)) {
            g_pose_clock_changed = 1;
            count = snapshot_read(out, max, cam);
        }
        previous = after;
    } else {
        memset(&previous, 0, sizeof(previous));
        InterlockedExchange(&g_tick_period, 0);
    }
    g_pose_clock_changed = 0;
    if(generation!=InterlockedCompareExchange(&g_scene_generation,0,0)){
        if(cam)memset(cam,0,sizeof(*cam));return 0;
    }
    return count;
}

/* Project. */

int game_w2s(const RR_CAMERA* cam, const RR_V3* world, int w, int h,
             float* sx, float* sy) {
    if (!cam || !cam->valid || !world) return 0;
    if(cam->matrix_valid)return rr_camera_native_project(cam,world,w,h,sx,sy);

    float fx = cam->fwd.x, fy = cam->fwd.y, fz = cam->fwd.z;
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    if (fl < 1e-6f) return 0;
    fx /= fl; fy /= fl; fz /= fl;

    /* Prefer the camera's own basis (+0x48 right, +0x54 up): deriving it from
     * world up ignores camera roll and skews markers when the view tilts. */
    float rx = cam->right.x, ry = cam->right.y, rz = cam->right.z;
    float rl = sqrtf(rx * rx + ry * ry + rz * rz);
    float vx = cam->up.x, vy = cam->up.y, vz = cam->up.z;
    float vl = sqrtf(vx * vx + vy * vy + vz * vz);
    if (rl < 0.5f || rl > 1.5f || vl < 0.5f || vl > 1.5f) {
        const float ux = 0.0f, uy = 1.0f, uz = 0.0f;
        rx = uy * fz - uz * fy;
        ry = uz * fx - ux * fz;
        rz = ux * fy - uy * fx;
        rl = sqrtf(rx * rx + ry * ry + rz * rz);
        if (rl < 1e-4f) { rx = 1.0f; ry = 0.0f; rz = 0.0f; rl = 1.0f; }
        vx = fy * rz - fz * ry;
        vy = fz * rx - fx * rz;
        vz = fx * ry - fy * rx;
        vl = sqrtf(vx * vx + vy * vy + vz * vz);
        if (vl < 1e-4f) vl = 1.0f;
    }
    rx /= rl; ry /= rl; rz /= rl;
    vx /= vl; vy /= vl; vz /= vl;

    float dx = world->x - cam->pos.x;
    float dy = world->y - cam->pos.y;
    float dz = world->z - cam->pos.z;
    float cx = dx * rx + dy * ry + dz * rz;
    float cy = dx * vx + dy * vy + dz * vz;
    float cz = dx * fx + dy * fy + dz * fz;

    if (cz <= 0.05f) return 0;

    float aspect = (h > 0) ? (float)w / (float)h : 1.7778f;
    float tan_half = tanf(cam->fov * 3.14159265f / 360.0f);
    float ndc_x = (cx / cz) / (tan_half * aspect);
    float ndc_y = (cy / cz) / tan_half;

    if (sx) *sx = (ndc_x * 0.5f + 0.5f) * (float)w;
    if (sy) *sy = (0.5f - ndc_y * 0.5f) * (float)h;
    return (ndc_x > -1.2f && ndc_x < 1.2f && ndc_y > -1.2f && ndc_y < 1.2f) ? 1 : 0;
}

/* Normalize the camera and compute the lens once per mesh projection
 * batch instead of repeating square roots and tanf for every vertex.
 */
void game_w2s_many(const RR_CAMERA* cam, const RR_V3* world, int count, int w, int h, float* xy) {
    if (!world || !xy || count<=0) return;
    for (int i=0;i<count;++i) xy[i*2]=xy[i*2+1]=NAN;
    if (!cam || !cam->valid || w<=0 || h<=0) return;
    if(cam->matrix_valid){
        for(int i=0;i<count;++i)rr_camera_native_project(cam,world+i,w,h,xy+2*i,xy+2*i+1);
        return;
    }
    float fx=cam->fwd.x,fy=cam->fwd.y,fz=cam->fwd.z;
    float fl=sqrtf(fx*fx+fy*fy+fz*fz); if (fl<1e-6f || !isfinite(fl)) return;
    fx/=fl;fy/=fl;fz/=fl;
    float rx=cam->right.x,ry=cam->right.y,rz=cam->right.z,rl=sqrtf(rx*rx+ry*ry+rz*rz);
    float ux=cam->up.x,uy=cam->up.y,uz=cam->up.z,ul=sqrtf(ux*ux+uy*uy+uz*uz);
    if (rl<0.5f || rl>1.5f || ul<0.5f || ul>1.5f) {
        rx=fz;ry=0;rz=-fx;rl=sqrtf(rx*rx+rz*rz);
        if (rl<1e-4f) { rx=1;ry=rz=0;rl=1; }
        ux=fy*rz-fz*ry;uy=fz*rx-fx*rz;uz=fx*ry-fy*rx;
        ul=sqrtf(ux*ux+uy*uy+uz*uz);if(ul<1e-4f)ul=1;
    }
    rx/=rl;ry/=rl;rz/=rl;ux/=ul;uy/=ul;uz/=ul;
    float t=tanf(cam->fov*3.14159265f/360.0f);
    if (!isfinite(t) || fabsf(t)<1e-6f) return;
    float px=(float)h*0.5f/t,py=px;
    for (int i=0;i<count;++i) {
        float dx=world[i].x-cam->pos.x,dy=world[i].y-cam->pos.y,dz=world[i].z-cam->pos.z;
        float depth=dx*fx+dy*fy+dz*fz;
        if (!isfinite(depth) || depth<=0.05f) continue;
        float x=(dx*rx+dy*ry+dz*rz)/depth, y=(dx*ux+dy*uy+dz*uz)/depth;
        if (isfinite(x) && isfinite(y)) { xy[2*i]=w*0.5f+x*px; xy[2*i+1]=h*0.5f-y*py; }
    }
}
