#ifndef RR_MATERIAL_TYPES_H
#define RR_MATERIAL_TYPES_H
#include <stdint.h>
#include <stddef.h>
#define RR_MATERIAL_COMMANDS 128
#define RR_MATERIAL_TARGETS 8192
typedef uint64_t RR_GC_HANDLE;
typedef struct {uint64_t value;int32_t offset;uint32_t kind;} RR_MATERIAL_ARG;
/* kind: 0 literal, 1 load result + offset, 2 load pointer at result + offset. */
typedef struct {uint64_t function;RR_MATERIAL_ARG arg[4];uint64_t result;uint32_t fp,status;uint64_t receiver_native;} RR_MATERIAL_COMMAND;
typedef struct {
    uint64_t original,owner,world_slot,world;
    uint32_t pending,done,count,rejected;
    RR_MATERIAL_COMMAND commands[RR_MATERIAL_COMMANDS];
    unsigned char reserved[0x3F00-48-sizeof(RR_MATERIAL_COMMAND)*RR_MATERIAL_COMMANDS];
    uint32_t active;
    uint32_t executing_is_main;
    uint64_t main_thread_function;
} RR_MATERIAL_REMOTE;
typedef struct {uint32_t pid,generation;uint64_t owner,world_slot,world;} RR_MATERIAL_SCENE;
/* visibility_model follows the game's distance/arrest visibility state.
   flags: bit 0 permits a ShadowsOnly override; bit 1 marks a dead character. */
typedef struct {uint64_t renderer,native,klass;uint32_t color,palette;uint64_t visibility_model;uint32_t flags;} RR_MATERIAL_TARGET;
typedef char rr_material_command_size[sizeof(RR_MATERIAL_COMMAND)==96?1:-1];
typedef char rr_material_command_offset[offsetof(RR_MATERIAL_REMOTE,commands)==48?1:-1];
typedef char rr_material_active_offset[offsetof(RR_MATERIAL_REMOTE,active)==0x3F00?1:-1];
#endif
