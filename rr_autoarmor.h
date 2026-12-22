/* Replacement controller: only broken equipped vests trigger an inventory use.
   Commands are acknowledged once; success requires replicated equipment. */
#ifndef RR_AUTOARMOR_H
#define RR_AUTOARMOR_H
#include "rr_silent.h"
#include <string.h>
typedef struct {
    int valid,busy,amount,durability,slot,max_durability;
    uint64_t world,character,equipped,candidate;
    uint32_t raw;
    RR_INPUT_USE use;
} RR_ARMOR_SCAN;
typedef struct {
    uint64_t world,character,candidate;
    uint32_t serial,issued,next_at,raw;
    int slot,pending,seen_equipped;
    unsigned confirmed;
    RR_INPUT_USE use;
} RR_ARMOR_CONTROLLER;
int game_autoarmor_scan(const RR_PLAYER* local,RR_ARMOR_SCAN* out);
/* Durability stores accumulated wear: zero is new, the item's maximum is
   broken (InventoryExtensions.IsItemBroken, build 26726105, RVA 0x3931430). */
static int rr_armor_usable(int amount,int wear,int maximum){
    return amount>0&&wear>=0&&maximum>=0&&(!maximum||wear<maximum);
}
static RR_INPUT_USE rr_armor_tick(RR_ARMOR_CONTROLLER* s,const RR_ARMOR_SCAN* scan,
                                uint32_t now,uint32_t consumed,int enabled,int allowed){
    RR_INPUT_USE none={0};
    if(!enabled||!scan||!scan->valid){s->pending=0;s->seen_equipped=0;return none;}
    if(s->world!=scan->world||s->character!=scan->character){
        uint32_t serial=s->serial;unsigned confirmed=s->confirmed;memset(s,0,sizeof(*s));
        s->serial=serial;s->confirmed=confirmed;s->world=scan->world;s->character=scan->character;
    }
    if(scan->equipped)s->seen_equipped=1;
    int healthy=scan->equipped&&rr_armor_usable(scan->amount,scan->durability,scan->max_durability);
    if(s->pending){
        if(healthy){
            if(s->use.request==consumed&&scan->equipped==s->candidate)++s->confirmed;
            s->pending=0;s->next_at=now+500;return none;
        }
        if(!allowed){s->pending=0;s->next_at=now+500;return none;}
        if(s->use.request==consumed){
            if(now-s->issued>3000){s->pending=0;s->next_at=now+2500;}
            return none;
        }
        if(scan->busy||scan->candidate!=s->candidate||scan->slot!=s->slot||scan->raw!=s->raw||now-s->issued>750){
            s->pending=0;s->next_at=now+2500;return none;
        }
        return s->use;
    }
    if(healthy||!s->seen_equipped||!allowed||scan->busy||!scan->candidate||!scan->use.command||
       (int32_t)(now-s->next_at)<0)return none;
    do{if(!++s->serial)++s->serial;}while(s->serial==consumed);
    s->use=scan->use;s->use.request=s->serial;s->issued=now;s->candidate=scan->candidate;
    s->slot=scan->slot;s->raw=scan->raw;s->pending=1;return s->use;
}
#endif
