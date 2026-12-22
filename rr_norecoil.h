#ifndef RR_NORECOIL_H
#define RR_NORECOIL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t pid,frame;
    uint64_t updater,klass,recoil,recoil_class,frame_pointer,owner_slot,world_slot,world;
} RR_NR_SOURCE;
int game_norecoil_source(RR_NR_SOURCE* out);
/* 0 off, 1 ready, 2 unavailable, 3 dispatcher in use, 4 restore failed. */
int rr_norecoil_update(const RR_NR_SOURCE* source);
int rr_norecoil_disable(void);
void rr_norecoil_stop(void);
uint32_t rr_norecoil_count(void);
int rr_norecoil_error(void);
#ifdef __cplusplus
}
#endif
#endif
