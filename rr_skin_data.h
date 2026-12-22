/* Cosmetic data only. No executable allocation, code patches, native calls,
   input hooks, ownership fields, purchases or outgoing account messages. */
#ifndef RR_SKIN_DATA_H
#define RR_SKIN_DATA_H
#include "rr_mem.h"
#include "rr_unity.h"
#include <string.h>
typedef struct {
    uint64_t owner,owner_class,slot,data,data_class,original,applied;
    const char* type;
    int active;
} RR_SKIN_DATA_PATCH;
static int rr_skin_data_live(const RR_SKIN_DATA_PATCH* p){
    return p->active&&u_klass(p->owner)==p->owner_class&&rr_u64(p->slot)==p->data&&
           u_klass(p->data)==p->data_class&&u_is(p->data,"ReferenceData`1");
}
static int rr_skin_data_restore(RR_SKIN_DATA_PATCH* p){
    if(!p->active)return 1;
    if(!rr_skin_data_live(p)){memset(p,0,sizeof(*p));return 0;}
    uint64_t current=0;if(!rr_read(p->data+0x18,&current,8))return 0;
    /* A newer game update owns the field; do not overwrite it. */
    if(current!=p->applied){memset(p,0,sizeof(*p));return 1;}
    if(p->original&&!u_is(p->original,p->type))return 0;
    if(!rr_write(p->data+0x18,&p->original,8)||rr_u64(p->data+0x18)!=p->original)return 0;
    memset(p,0,sizeof(*p));return 1;
}
static int rr_skin_data_apply(RR_SKIN_DATA_PATCH* p,uint64_t owner,uint64_t slot,uint64_t target,const char* type){
    uint64_t data=rr_u64(slot),current=0;
    if(!u_valid(owner)||!u_is(data,"ReferenceData`1")||!u_is(target,type)||
       !rr_read(data+0x18,&current,8)||(current&&!u_is(current,type)))return 0;
    if(p->active&&(p->owner!=owner||p->data!=data||strcmp(p->type,type))&&!rr_skin_data_restore(p))return 0;
    RR_SKIN_DATA_PATCH next={owner,u_klass(owner),slot,data,u_klass(data),current,target,type,1};
    if(p->active&&current==p->applied)next.original=p->original;
    if(!rr_skin_data_live(&next)||rr_u64(data+0x18)!=current)return 0;
    if(current==target){*p=next;return 1;}
    /* The new descriptor remains rooted in the game's References catalog. */
    if(!rr_write(data+0x18,&target,8))return 0;
    *p=next;
    return rr_skin_data_live(p)&&rr_u64(data+0x18)==target;
}
#endif
