#ifndef RR_SILENT_H
#define RR_SILENT_H
#include "rr_game.h"
enum {RR_SILENT_OFF,RR_SILENT_READY,RR_SILENT_UNAVAILABLE,RR_SILENT_IN_USE,RR_SILENT_RESTORE_FAILED};
/* Prepare a target independently of input bindings. The gate redirects only
   returned BattleInputData values whose IsShotInput is true; it never creates
   a shot or changes the source model. Every queued shot uses the same path. */
int rr_silent_update(const RR_SILENT_SOURCE* source,int target_valid,int on_shot,float yaw,float pitch);
int rr_input_shot_pending(const RR_SILENT_SOURCE* source);
/* One acknowledged normal game interaction; an existing manual command wins. */
typedef struct {uint64_t command;int32_t id;uint32_t request;int freeze;uint64_t armor_action,armor_source,armor_target;
    uint64_t armor_move,armor_box,armor_class,armor_set;} RR_INPUT_USE;
int rr_input_update(const RR_SILENT_SOURCE* source,int target_valid,int on_shot,float yaw,float pitch,const RR_INPUT_USE* use);
uint32_t rr_input_use_consumed(void);
int rr_silent_disable(void);
void rr_silent_stop(void);
int rr_silent_angles(RR_V3 origin,RR_V3 target,float* yaw,float* pitch);
#endif
