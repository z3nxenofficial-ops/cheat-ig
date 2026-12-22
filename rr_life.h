#ifndef RR_LIFE_H
#define RR_LIFE_H
#include <stdint.h>
/* KnockoutModel.IsKnockedOut (26726105, RVA 0x48F51C0) first compares
   EndTs with ReplicationUtil.MinTs. Phase alone can remain knocked_out. */
static int rr_life_downed(int end_known,int64_t end,int64_t minimum,uint64_t phase,uint64_t knocked,uint64_t revived){
    if(!end_known)return -1;
    if(end==minimum)return 0;
    if(phase==UINT64_MAX)return -1;
    if(!phase)return 0;
    if(knocked&&phase==knocked)return 1;
    if(revived&&phase==revived)return 0;
    return -1;
}
#endif
