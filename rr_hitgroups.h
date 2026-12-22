/* Category masks, stable sampling cadence and percentage arithmetic. */
#ifndef RR_HITGROUPS_H
#define RR_HITGROUPS_H
#include "rr_aim.h"
#include "menu_bridge.h"
#include <stdint.h>
enum { RR_HG_HEAD,RR_HG_BODY,RR_HG_ARMS,RR_HG_HANDS,RR_HG_LEGS,RR_HG_FEET,RR_HG_COUNT };
#define RR_HG_ALL 63u
static inline int rr_hg_category(int area){
    switch(area){
    case RR_AIM_HEAD:case RR_AIM_FACE:return RR_HG_HEAD;
    case RR_AIM_NECK:case RR_AIM_CHEST:case RR_AIM_PELVIS:return RR_HG_BODY;
    case RR_AIM_ARMS:return RR_HG_ARMS;case RR_AIM_HANDS:return RR_HG_HANDS;
    case RR_AIM_LEGS:return RR_HG_LEGS;case RR_AIM_FEET:return RR_HG_FEET;
    default:return -1;
    }
}
static inline unsigned rr_hg_legacy_mask(int area){int category=rr_hg_category(area);return category<0?0u:1u<<category;}
static inline unsigned rr_hg_mask(const BR_Config* c){return c->aa_regions?(unsigned)c->aa_regions&RR_HG_ALL:rr_hg_legacy_mask(c->aa_bone);}
static inline int rr_hg_count(unsigned mask){int n=0;for(int i=0;i<RR_HG_COUNT;++i)n+=(mask>>i)&1u;return n;}
static inline void rr_hg_weights(const BR_Config* c,int out[RR_HG_COUNT]){
    out[0]=c->aa_weight_head;out[1]=c->aa_weight_body;out[2]=c->aa_weight_arms;
    out[3]=c->aa_weight_hands;out[4]=c->aa_weight_legs;out[5]=c->aa_weight_feet;
}
static inline void rr_hg_percent(unsigned mask,const int input[RR_HG_COUNT],int out[RR_HG_COUNT]){
    int sum=0,count=rr_hg_count(mask),used=0;
    for(int i=0;i<RR_HG_COUNT;++i){out[i]=0;if(mask&(1u<<i))sum+=input[i]>0?input[i]:0;}
    if(!count)return;
    for(int i=0;i<RR_HG_COUNT;++i)if(mask&(1u<<i)){
        out[i]=sum?(input[i]>0?input[i]:0)*100/sum:100/count;used+=out[i];
    }
    /* Assign rounding remainders to positive entries, retaining true zeroes. */
    for(int i=0;used<100;i=(i+1)%RR_HG_COUNT)if((mask&(1u<<i))&&(!sum||input[i]>0)){++out[i];++used;}
}
static inline void rr_hg_adjust(unsigned mask,int values[RR_HG_COUNT],int changed,int percent){
    int remaining[RR_HG_COUNT],normalized[RR_HG_COUNT];
    if(!(mask&(1u<<changed)))return;
    for(int i=0;i<RR_HG_COUNT;++i)remaining[i]=values[i];
    unsigned others=mask&~(1u<<changed);
    if(!others){values[changed]=100;return;}
    if(percent<0)percent=0;if(percent>100)percent=100;
    rr_hg_percent(others,remaining,normalized);int used=percent;
    for(int i=0;i<RR_HG_COUNT;++i){values[i]=(others&(1u<<i))?normalized[i]*(100-percent)/100:0;used+=values[i];}
    values[changed]=percent;
    for(int i=0;used<100;i=(i+1)%RR_HG_COUNT)if(others&(1u<<i)){++values[i];++used;}
}
static inline int rr_hg_choose(unsigned available,const int weights[RR_HG_COUNT],uint32_t ticket){
    unsigned total=0;
    for(int i=0;i<RR_HG_COUNT;++i)if((available&(1u<<i))&&weights[i]>0)total+=(unsigned)weights[i];
    if(!total)return -1;
    unsigned roll=(unsigned)(((uint64_t)ticket*total)>>32);
    for(int i=0;i<RR_HG_COUNT;++i)if((available&(1u<<i))&&weights[i]>0){
        if(roll<(unsigned)weights[i])return i;roll-=(unsigned)weights[i];
    }
    return -1;
}
typedef struct {uint32_t random,ticket,at,signature;int active,firing;} RR_HG_CYCLE;
static inline uint32_t rr_hg_cycle(RR_HG_CYCLE* state,const BR_Config* c,unsigned now,int active,int firing){
    int weights[RR_HG_COUNT];rr_hg_weights(c,weights);
    uint32_t signature=(uint32_t)c->aa_regions*97u+(uint32_t)c->aa_bone;
    for(int i=0;i<RR_HG_COUNT;++i)signature=signature*16777619u^(uint32_t)weights[i];
    if(rr_hg_count(rr_hg_mask(c))<=1){
        state->ticket=0;state->active=0;state->firing=0;state->signature=signature;return 0;
    }
    unsigned interval=c->aa_bone_interval>0?(unsigned)c->aa_bone_interval:180u;
    if(interval<80)interval=80;if(interval>1000)interval=1000;
    if(active&&(!state->active||signature!=state->signature||(firing&&!state->firing)||(firing&&now-state->at>=interval))){
        if(!state->random)state->random=now^0x9e3779b9u;
        if(!state->random)state->random=1;
        uint32_t x=state->random;x^=x<<13;x^=x>>17;x^=x<<5;
        state->random=state->ticket=x;state->at=now;
    }
    state->signature=signature;state->active=active;state->firing=firing;
    return state->ticket;
}
#endif
