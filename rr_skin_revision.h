#ifndef RR_SKIN_REVISION_H
#define RR_SKIN_REVISION_H
#include <stdint.h>
typedef struct {uint64_t signature;uint32_t version;int valid;} RR_SKIN_REVISION;
/* The game serializer permits ONLY 0..3. Publish once for the full outfit. */
static uint32_t rr_skin_revision_step(RR_SKIN_REVISION* state,uint64_t signature,uint32_t observed){
    if(!state->valid||state->signature!=signature){
        state->version=((state->valid?state->version:observed)+1u)&3u;state->signature=signature;state->valid=1;
    }
    return state->version;
}
#endif
