#ifndef RR_SILENT_TYPES_H
#define RR_SILENT_TYPES_H
#include <stdint.h>
#include <stddef.h>
#define RR_SILENT_MAGIC UINT64_C(0x525253494C454E54)
#define RR_SILENT_ABI 9u
#define RR_SILENT_CODE_OFFSET 0x1000u
enum { RR_SILENT_TARGET_VALID=1,RR_SILENT_ON_SHOT=2,RR_INPUT_USE_ENTITY=4,RR_INPUT_FREEZE=8,RR_INPUT_ARMOR=16 };
typedef struct {
    uint64_t magic;
    uint32_t version,size;
    uint64_t original,slot;
    volatile uint32_t seq;
    uint32_t flags;
    uint64_t model,frame_pointer;
    uint32_t frame,controller;
    float yaw,pitch;
    volatile uint32_t redirected,entered;
    volatile uint32_t matched;
    uint64_t use_command;
    int32_t use_id;
    uint32_t use_request;
    volatile uint32_t use_consumed,use_injected;
    uint64_t armor_action,armor_source,armor_target;
    uint64_t armor_move,armor_box,armor_class,armor_set;
} RR_SILENT_REMOTE;
typedef char rr_silent_size_check[sizeof(RR_SILENT_REMOTE)==168?1:-1];
typedef char rr_input_command_check[offsetof(RR_SILENT_REMOTE,use_command)==88?1:-1];
typedef char rr_input_ack_check[offsetof(RR_SILENT_REMOTE,use_consumed)==104?1:-1];
typedef char rr_silent_seq_check[offsetof(RR_SILENT_REMOTE,seq)==32?1:-1];
typedef char rr_silent_angles_check[offsetof(RR_SILENT_REMOTE,yaw)==64?1:-1];
typedef char rr_silent_counter_check[offsetof(RR_SILENT_REMOTE,entered)==76?1:-1];
#endif
