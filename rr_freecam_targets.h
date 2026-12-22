/* Camera-only flight must not select streamed-out gameplay/NPC providers. */
#ifndef RR_FREECAM_TARGETS_H
#define RR_FREECAM_TARGETS_H
#include "rr_freecam.h"
#define RR_FCT_MAGIC UINT64_C(0x5252464354474554)
#define RR_FCT_ABI 1u
#define RR_FCT_CODE 0x1000u
typedef struct {
    uint64_t magic;uint32_t version,size;uint64_t original,slot;
    volatile uint32_t seq;uint32_t armed;uint64_t models[2],frame_pointer;
    uint32_t frame,controller;uint64_t klass;volatile uint32_t suppressed;uint32_t pad;
} RR_FCT_REMOTE;
typedef char rr_fct_size[sizeof(RR_FCT_REMOTE)==88?1:-1];
typedef char rr_fct_frame_offset[offsetof(RR_FCT_REMOTE,frame_pointer)==56?1:-1];
int rr_fc_targets_update(const RR_FC_SOURCE* source);
/* Called only after the normal camera dispatcher has been restored.
   A short drain keeps gameplay queries blocked until that view is published. */
int rr_fc_targets_disable(void);
#endif
