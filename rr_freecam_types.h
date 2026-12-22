#ifndef RR_FREECAM_TYPES_H
#define RR_FREECAM_TYPES_H
#include <stdint.h>
#include <stddef.h>
#define RR_FC_MAGIC UINT64_C(0x5252465245454341)
#define RR_FC_ABI 2u
#define RR_FC_CODE 0x1000u
typedef struct {
    uint64_t magic;uint32_t version,size;uint64_t original,slot;
    volatile uint32_t seq;uint32_t active;uint64_t model,frame_pointer;
    uint32_t frame,controller;float position[3],rotation[4];uint32_t state_offset;
    volatile uint32_t applied;uint32_t reserved;
    uint64_t slots[4];uint32_t nslots,reserved2;
} RR_FC_REMOTE;
typedef char rr_fc_size[sizeof(RR_FC_REMOTE)==144?1:-1];
typedef char rr_fc_pose_offset[offsetof(RR_FC_REMOTE,position)==64?1:-1];
typedef char rr_fc_state_offset[offsetof(RR_FC_REMOTE,state_offset)==92?1:-1];
#endif
