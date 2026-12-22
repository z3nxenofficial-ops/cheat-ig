/* Pure snapshot selection; no process access, hooks or input generation. */
#ifndef RR_SILENT_TARGET_H
#define RR_SILENT_TARGET_H
#include "rr_aim.h"

typedef struct {
    uint64_t addr,rig;
    int32_t id;
    unsigned at;
    RR_V3 position,velocity;
    int moving,crouch,inveh,full_rig;
    unsigned steady;
} RR_ST_TRACK;
typedef struct {
    uint64_t world,locked_addr;
    int32_t locked_id;
    int group,area; /* requested and actually selected area; area=-1 without a target */
    RR_ST_TRACK track[RR_MAX_PLAYERS];
} RR_ST_STATE;
void rr_st_reset(RR_ST_STATE* state);
/* Observe while the mode is enabled, including between physical trigger holds.
 * Reusing a rendered pose must retain its original timestamp. */
void rr_st_observe(RR_ST_STATE* state,uint64_t world,const RR_PLAYER* players,int count,
                   unsigned snapshot_at,unsigned now);
/* Compensate the measured pose's age using retained, consistent motion samples. */
RR_V3 rr_st_age_correct(RR_ST_STATE* state,const RR_PLAYER* player,RR_V3 point,int group,
                         unsigned snapshot_at,unsigned now);
/* The configured area is preferred. If blocked or unavailable, try measured
 * visible torso/limb points on that same player before considering another.
 * clear must return 1 for clear; 0 and unknown values are rejected. */
RR_AIM_PICK rr_st_pick(RR_ST_STATE* state,const RR_PLAYER* players,int count,
                       const RR_CAMERA* camera,int width,int height,const struct BR_Config* config,
                       unsigned snapshot_at,unsigned now,int held,int (*clear)(RR_V3,RR_V3));
#endif
