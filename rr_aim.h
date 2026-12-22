/* rr_aim.h - Target-region selection and bounded mouse-steering math. */
#ifndef RR_AIM_H
#define RR_AIM_H
#include "rr_game.h"
/* Profile IDs 0..6 retain their saved-setting meanings. Each full-rig area
 * chooses among real joints; ties use renderer order.
 */
enum { RR_AIM_HEAD, RR_AIM_NECK, RR_AIM_CHEST, RR_AIM_PELVIS,
       RR_AIM_CLOSEST, RR_AIM_ARMS, RR_AIM_LEGS, RR_AIM_FACE,
       RR_AIM_HANDS, RR_AIM_FEET, RR_AIM_AUTO, RR_AIM_GROUP_COUNT };
int rr_aim_bone_in_group(int group, int bone);
int rr_aim_point(const RR_PLAYER* player, int group, const RR_CAMERA* camera,
                 int width, int height, RR_V3* out);
/* Measured region centres shared with silent targeting; no estimated height. */
int rr_aim_region_point(const RR_PLAYER* player,int group,int side,RR_V3* out);
/* When choosing among points, prefer the closest one whose ray is clear. */
int rr_aim_visible_point(const RR_PLAYER* player, int group, const RR_CAMERA* camera,
                         int width, int height, RR_V3* out, int (*clear)(RR_V3, RR_V3));
/* Shared measured-point evaluator: nearest eligible point without head priority.
 * A non-null query requires confirmed visibility; null disables that check. */
int rr_aim_auto_point(const RR_PLAYER* player,const RR_CAMERA* camera,int width,int height,
                      float radius,RR_V3* out,int (*clear)(RR_V3,RR_V3));
int rr_aim_auto_sampled_point(const RR_PLAYER* player,const RR_CAMERA* camera,int width,int height,
                              float radius,RR_V3* out,int (*clear)(RR_V3,RR_V3),int multipoint);

struct BR_Config;
int rr_aim_configured_point(const RR_PLAYER* player,const RR_CAMERA* camera,int width,int height,
                            float radius,const struct BR_Config* config,RR_V3* out,int (*clear)(RR_V3,RR_V3));
/* Map one mode's independent settings to the common target selector. */
void rr_aim_config(const struct BR_Config* source,int silent,struct BR_Config* out);
int rr_aim_target_allowed(const RR_PLAYER* player,const struct BR_Config* config);
typedef struct {
    const RR_PLAYER* player;
    RR_V3 point;
    float dx, dy;
} RR_AIM_PICK;

/* A held lock restricts selection to the original player, even outside the acquisition ring. */
RR_AIM_PICK rr_aim_pick(const RR_PLAYER* players, int count, const RR_CAMERA* camera,
                       int width, int height, const struct BR_Config* config,
                       uint64_t locked_addr, int32_t locked_id, int (*clear)(RR_V3, RR_V3));

typedef struct { float carry_x, carry_y; } RR_AIM_STEER;

/* RRTool Public mouse controller: counts per 1080p/60-degree reference pixel
 * times 100. Values 1..10 preserve the original smoothing response; 0 keeps
 * the existing explicit no-smoothing option with bounded output. */
void rr_aim_calibrated_step(RR_AIM_STEER* state,float dx,float dy,float fov,int height,
                           int smooth,int calibration,unsigned elapsed_ms,int firing,int* mx,int* my);
int rr_aim_motion_point(RR_V3 point,RR_V3 position,RR_V3 previous,
                       unsigned sample_ms,unsigned age_ms,int smooth,RR_V3* out);
/* Convert a measured yaw change into the controller's reference-pixel units. */
int rr_aim_calibration(float yaw_delta,unsigned counts,int* calibration);
typedef struct {
    uint32_t frame,sent_frame;
    unsigned sent_at;
    uint64_t camera_source;
    RR_Q4 sent_rotation;
    int have_frame,pending;
} RR_AIM_INPUT;
/* Consume each camera frame once. An unchanged pose can delay a previous
 * input for one frame, but cannot suspend tracking indefinitely. */
int rr_aim_frame_ready(RR_AIM_INPUT* state,const RR_CAMERA* camera,unsigned now);
void rr_aim_input_sent(RR_AIM_INPUT* state,const RR_CAMERA* camera,unsigned now);
/* Convert projection error to angular input using the game's current mouse
 * sensitivity. Smooth 0 applies the full correction; 1..100 increase the
 * response time. Call once per new camera frame, after prior input is consumed. */
void rr_aim_step(RR_AIM_STEER* state, float dx, float dy, float fov, int height,
                 int smooth, float degrees_per_count, unsigned elapsed_ms, int* mx, int* my);
/* Runtime steering uses world yaw/pitch, including a pitched or rolled view. */
void rr_aim_track_step(RR_AIM_STEER* state,RR_V3 point,const RR_CAMERA* camera,
                       int smooth,float degrees_per_count,unsigned elapsed_ms,int* mx,int* my);

#endif
