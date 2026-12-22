#ifndef RR_NORECOIL_TYPES_H
#define RR_NORECOIL_TYPES_H
#include <stdint.h>
#include <stddef.h>
#define RR_NR_MAGIC UINT64_C(0x52524e4f52454331)
#define RR_NR_CODE 0x1000u
#define RR_NR_UPDATE_RVA 0xB248D0u
/* SpriteRecoilModelUpdater.Update, build 26866884. */
static const unsigned char rr_nr_update_prefix[]={0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x40,0xf2,0x0f,0x10,0x41,0x48,0x33,0xd2,0xf2,0x0f,0x11,0x44,0x24,0x50,0x48,0x8b,0xd9,0x0f,0x29,0x74,0x24,0x30,0xe8};
typedef struct {
    uint64_t magic;
    uint32_t version,size;
    uint64_t original,slot,recoil,recoil_class,frame_pointer;
    uint32_t frame,enabled,suppressed,controller;
    uint64_t owner_slot,world_slot,world;
} RR_NR_REMOTE;
typedef char rr_nr_size_check[sizeof(RR_NR_REMOTE)==96?1:-1];
typedef char rr_nr_enabled_check[offsetof(RR_NR_REMOTE,enabled)==60?1:-1];
#endif
