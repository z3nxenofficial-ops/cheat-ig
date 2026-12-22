/* Nearby pickup uses ordinary game commands; no item/state/position writes. */
#ifndef RR_AUTOLOOT_H
#define RR_AUTOLOOT_H
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "rr_game.h"
#include "rr_silent.h"
#include "menu_bridge.h"
#define RR_AL_MAX 48
#define RR_AL_CELLS 256
enum {RR_AL_OFF,RR_AL_IDLE,RR_AL_PAUSED,RR_AL_NO_SPACE,RR_AL_WAITING,RR_AL_UNAVAILABLE,RR_AL_PICKING};
typedef struct {uint64_t item;int w,h,stack,max_stack;uint32_t raw,payload,durability;} RR_AL_SLOT;
typedef struct {int w,h,count;RR_AL_SLOT slot[RR_AL_CELLS];uint64_t signature;} RR_AL_INVENTORY;
typedef struct {
    uint64_t object,item,start,stop;int32_t id;int kind,rarity,cash,count,w,h,stack,space,take_ms;
    RR_V3 pos;char name[64];
} RR_AL_ITEM;
typedef struct {
    uint64_t world,character;int valid,busy,busy_id,items;
    RR_AL_INVENTORY inventory;RR_AL_ITEM item[RR_AL_MAX];
} RR_AL_SCAN;
/* Includes current local inventory and only streamed objects within range. */
int game_autoloot_scan(const RR_PLAYER* local,int range_cm,RR_AL_SCAN* out);

static int rr_al_selected(const BR_Config* c,const RR_AL_ITEM* item){
    return item->cash?c->auto_loot_cash:((item->rarity==4&&c->auto_loot_epic)||(item->rarity==5&&c->auto_loot_legendary));
}
/* Mark every cell of an anchored item before testing rectangular placement.
   Full matching stacks are never mistaken for free capacity. */
static int rr_al_fits(const RR_AL_INVENTORY* inv,const RR_AL_ITEM* item){
    unsigned char occupied[RR_AL_CELLS]={0};
    if(inv->w<1||inv->h<1||inv->w>32||inv->h>32||inv->w*inv->h>RR_AL_CELLS||
       inv->count!=inv->w*inv->h||item->count<1||item->w<1||item->h<1||item->stack<1)return 0;
    int left=item->count;
    for(int i=0;i<inv->count;++i){
        const RR_AL_SLOT* s=&inv->slot[i];if(!s->item)continue;
        int x=i%inv->w,y=i/inv->w;
        if(s->w<1||s->h<1||x+s->w>inv->w||y+s->h>inv->h||s->stack<1||s->stack>s->max_stack)return 0;
        for(int dy=0;dy<s->h;++dy)for(int dx=0;dx<s->w;++dx){
            int cell=(y+dy)*inv->w+x+dx;if(occupied[cell])return 0;occupied[cell]=1;
        }
        if(s->item==item->item&&s->max_stack==item->stack){left-=s->max_stack-s->stack;}
    }
    if(left<=0)return 1;
    for(int y=0;y+item->h<=inv->h;++y)for(int x=0;x+item->w<=inv->w;++x){
        int clear=1;
        for(int dy=0;dy<item->h;++dy)for(int dx=0;dx<item->w;++dx)if(occupied[(y+dy)*inv->w+x+dx])clear=0;
        if(!clear)continue;
        for(int dy=0;dy<item->h;++dy)for(int dx=0;dx<item->w;++dx)occupied[(y+dy)*inv->w+x+dx]=1;
        left-=item->stack;if(left<=0)return 1;
    }
    return 0;
}
typedef struct {uint64_t object;uint32_t until;} RR_AL_COOLDOWN;
typedef struct {
    uint64_t world,character,before_inventory;uint32_t serial,issued,acked_at,next_at;
    RR_INPUT_USE pending;RR_AL_ITEM active;int active_valid,acked,stopping,status;
    unsigned confirmed;RR_AL_COOLDOWN blocked[16];unsigned blocked_at;
} RR_AL_CONTROLLER;
static int rr_al_before(uint32_t now,uint32_t deadline){return (int32_t)(now-deadline)<0;}
static void rr_al_clear_active(RR_AL_CONTROLLER* s){s->pending=(RR_INPUT_USE){0};s->active_valid=s->acked=0;}
static void rr_al_block(RR_AL_CONTROLLER* s,uint32_t now){
    s->blocked[s->blocked_at++%16]=(RR_AL_COOLDOWN){s->active.object,now+2500};
    rr_al_clear_active(s);s->next_at=now+300;
}
static uint32_t rr_al_request(RR_AL_CONTROLLER* s,uint32_t consumed){
    do{if(!++s->serial)++s->serial;}while(s->serial==consumed);return s->serial;
}
static RR_INPUT_USE rr_al_abort(RR_AL_CONTROLLER* s,const RR_AL_SCAN* scan,uint32_t now,uint32_t consumed){
    if(s->active_valid&&s->acked&&scan->busy&&scan->busy_id==s->active.id&&s->active.stop){
        s->pending=(RR_INPUT_USE){s->active.stop,s->active.id,rr_al_request(s,consumed)};
        s->active_valid=0;s->stopping=1;s->issued=now;return s->pending;
    }
    rr_al_clear_active(s);return s->pending;
}
/* Each start is consumed at most once. Success requires the replicated loot
   to disappear/change, never just the input acknowledgement. */
static RR_INPUT_USE rr_al_tick(RR_AL_CONTROLLER* s,const BR_Config* config,const RR_AL_SCAN* scan,
                              uint32_t now,uint32_t consumed,int allowed){
    RR_INPUT_USE none={0};
    if(!scan||!scan->valid){rr_al_clear_active(s);s->stopping=0;s->status=config->auto_loot?RR_AL_UNAVAILABLE:RR_AL_OFF;return none;}
    if(s->world!=scan->world||s->character!=scan->character){
        unsigned serial=s->serial,confirmed=s->confirmed;memset(s,0,sizeof(*s));
        s->serial=serial;s->confirmed=confirmed;s->world=scan->world;s->character=scan->character;
    }
    if(s->stopping){
        if(s->pending.request==consumed||now-s->issued>750){s->stopping=0;rr_al_clear_active(s);s->next_at=now+300;}
        else return s->pending;
    }
    if(s->active_valid&&s->pending.request&&s->pending.request==consumed&&!s->acked){
        s->acked=1;s->acked_at=now;s->pending=(RR_INPUT_USE){0};
    }
    if(!config->auto_loot||!allowed){s->status=config->auto_loot?RR_AL_PAUSED:RR_AL_OFF;return rr_al_abort(s,scan,now,consumed);}
    if(s->active_valid){
        const RR_AL_ITEM* current=NULL;
        for(int i=0;i<scan->items;++i)if(scan->item[i].object==s->active.object&&scan->item[i].id==s->active.id){current=&scan->item[i];break;}
        if(s->pending.request&&consumed==s->pending.request&&!s->acked){s->acked=1;s->acked_at=now;s->pending=(RR_INPUT_USE){0};}
        if(!current||current->item!=s->active.item||current->count<s->active.count){
            /* A stale/missing scan must not count as inventory confirmation. */
            if(s->acked&&scan->inventory.signature!=s->before_inventory){++s->confirmed;}
            rr_al_clear_active(s);s->next_at=now+300;
        }else if(!rr_al_selected(config,current)||!current->space||!current->start){return rr_al_abort(s,scan,now,consumed);}
        else if(scan->busy&&scan->busy_id!=s->active.id){rr_al_block(s,now);}
        else if((!s->acked&&now-s->issued>750)||(s->acked&&now-s->acked_at>(uint32_t)(s->active.take_ms+1800))){rr_al_block(s,now);}
        else {s->status=scan->busy?RR_AL_PICKING:RR_AL_WAITING;return s->pending;}
    }
    s->status=scan->busy?RR_AL_PAUSED:RR_AL_IDLE;
    if(scan->busy||rr_al_before(now,s->next_at))return none;
    const RR_AL_ITEM* best=NULL;int no_space=0;
    for(int i=0;i<scan->items;++i){
        const RR_AL_ITEM* item=&scan->item[i];if(!rr_al_selected(config,item))continue;
        if(!item->space){no_space=1;continue;}
        int blocked=0;for(int j=0;j<16;++j)if(s->blocked[j].object==item->object&&rr_al_before(now,s->blocked[j].until))blocked=1;
        if(blocked||!item->start)continue;
        /* Reader orders nearest first. */
        best=item;break;
    }
    if(!best){if(no_space)s->status=RR_AL_NO_SPACE;return none;}
    rr_al_request(s,consumed);
    s->active=*best;s->active_valid=1;s->acked=0;s->issued=now;
    /* Save the before-inventory separately from the wire command. */
    s->before_inventory=scan->inventory.signature;
    s->pending=(RR_INPUT_USE){best->start,best->id,s->serial};s->status=RR_AL_WAITING;return s->pending;
}
#endif
