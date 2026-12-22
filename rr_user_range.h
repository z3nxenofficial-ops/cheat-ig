#ifndef RR_USER_RANGE_H
#define RR_USER_RANGE_H
#include <stdint.h>
#include <stddef.h>
/* This client reads target-process user memory only. Never forward a kernel
   address or a wrapped range to the transport, even for stale metadata. */
static int rr_user_range(uint64_t address,size_t bytes){
    const uint64_t highest=UINT64_C(0x00007FFFFFFFFFFF);
    return bytes>0&&address>=UINT64_C(0x10000)&&address<=highest&&
           (uint64_t)(bytes-1)<=highest-address;
}
#endif
