/* Client inventory reveal only. The game performs its normal Open cleanup,
   slot removal and item-move unlocking on the next UI update. No inventory,
   interaction time, lock, drilling or replicated data is edited here.
   Layouts verified against build 26866884 and its native reveal updater. */
#ifndef RR_INSTANT_LOOT_H
#define RR_INSTANT_LOOT_H
#include <stdint.h>
#include <string.h>
#include "rr_mem.h"
#include "rr_unity.h"

#define RR_IL_LIMIT 256
#define RR_IL_BUDGET 768
typedef struct {
    uint64_t module,game,list,items,screens;
    uint32_t pid;int checked,supported,index,version;
} RR_IL_STATE;
typedef struct {uint64_t items;int count,version;uint64_t values[RR_IL_LIMIT];} RR_IL_LIST;
typedef struct {uint64_t screens,dialog,current,dictionary,entries;int version,budget,completed;} RR_IL_WALK;
static const struct {uint32_t rva;unsigned char bytes[24];} rr_il_native[]={
    {0xA5CE40u,{0x40,0x55,0x53,0x48,0x8D,0x6C,0x24,0xB1,0x48,0x81,0xEC,0xB8,0x00,0x00,0x00,0x80,0x3D,0xEA,0xE1,0xC1,0x07,0x00,0x48,0x8B}},
    {0xA5D630u,{0x40,0x53,0x48,0x83,0xEC,0x20,0x80,0x3D,0x07,0xDA,0xC1,0x07,0x00,0x48,0x8B,0xD9,0x75,0x1F,0x48,0x8D,0x0D,0x2F,0xBB,0x7A}}
};
static int rr_il_supported(uint64_t module){
    unsigned char bytes[24];if(!PL(module))return 0;
    for(unsigned i=0;i<sizeof(rr_il_native)/sizeof(rr_il_native[0]);++i)
        if(!rr_read(module+rr_il_native[i].rva,bytes,sizeof(bytes))||memcmp(bytes,rr_il_native[i].bytes,sizeof(bytes)))return 0;
    return 1;
}
static int rr_il_list(uint64_t list,RR_IL_LIST* out){
    uint64_t capacity=0;unsigned char header[16],check[16];memset(out,0,sizeof(*out));
    if(!PL(list)||!rr_read(list+0x10,header,sizeof(header)))return 0;
    memcpy(&out->items,header,8);memcpy(&out->count,header+8,4);memcpy(&out->version,header+12,4);
    if(!PL(out->items)||out->count<0||out->count>RR_IL_LIMIT||
       !rr_read(out->items+0x18,&capacity,8)||capacity<(unsigned)out->count||capacity>65536)return 0;
    if(out->count&&!rr_read(out->items+0x20,out->values,(size_t)out->count*8))return 0;
    return rr_read(list+0x10,check,sizeof(check))&&!memcmp(header,check,sizeof(header));
}
static int rr_il_dialog_live(const RR_IL_WALK* walk){
    return u_is(walk->screens,"Game.Screens.ScreensUpdater")&&
           rr_u64(walk->screens+0x20)==walk->dictionary&&rr_u64(walk->dictionary+0x18)==walk->entries&&
           rr_i32(walk->dictionary+0x24)==walk->version&&
           u_is(walk->dialog,"Game.Battle.Inventory.InventoryDialogModel")&&
           rr_i32(walk->dialog+0x10)==1&&rr_u64(walk->dialog+0x18)==walk->current;
}
static void rr_il_slot(RR_IL_WALK* walk,uint64_t slot){
    unsigned char data[0x64],again[0x64];uint64_t model,context,content;int index,state;
    if(!rr_il_dialog_live(walk)||!rr_read(slot+0x20,data,sizeof(data)))return;
    memcpy(&model,data,8);memcpy(&context,data+0x28,8);memcpy(&index,data+0x38,4);
    memcpy(&content,data+0x50,8);memcpy(&state,data+0x60,4);
    if(index<0||index>=RR_IL_LIMIT||state<0||state>=3||!PL(context)||!PL(content)||
       !u_is(model,"Game.Global.Inventory.Reveal.Models.RevealContainerModel"))return;
    /* Do not touch disposed/reused pool items or another container opened
       while this read was in flight. Only the scalar Open state is written. */
    if(!rr_read(slot+0x20,again,sizeof(again))||memcmp(data,again,sizeof(data))||
       !u_is(slot,"Game.Battle.Inventory.Reveal.InventoryCellsRevealSlotUpdater")||!rr_il_dialog_live(walk))return;
    state=3;
    if(rr_write(slot+0x80,&state,sizeof(state)))++walk->completed;
}
static void rr_il_visit(RR_IL_WALK* walk,uint64_t object,int depth){
    if(!PL(object)||depth>8||--walk->budget<0)return;
    if(u_is(object,"Game.Battle.Inventory.Reveal.InventoryCellsRevealSlotUpdater")){rr_il_slot(walk,object);return;}
    unsigned offset=0;
    if(u_is(object,"Core.Updater.CompositeUpdater"))offset=0x10;
    else if(u_is(object,"Game.Battle.InventoryContainer.InventoryContainerDialogUpdater")||
            u_is(object,"Game.Battle.LootDialog.LootDialogUpdater")||
            u_is(object,"Game.Battle.PlotContainer.PlotContainerDialogUpdater")||
            u_is(object,"Game.Battle.Trunk.TrunkDialogUpdater")||
            u_is(object,"Game.Battle.StorageBox.StorageBoxDialogUpdater")||
            u_is(object,"Game.Battle.VehicleLoot.VehicleLootDialogUpdater")||
            u_is(object,"Game.Battle.CopSalary.CopSalaryDialogUpdater")||
            u_is(object,"Game.Battle.Inventory.Reveal.InventoryCellsRevealUpdater"))offset=0x20;
    if(!offset)return;
    RR_IL_LIST children;uint64_t list=rr_u64(object+offset);
    if(!rr_il_list(list,&children))return;
    for(int i=0;i<children.count&&walk->budget>0;++i){
        if(rr_u64(object+offset)!=list||rr_i32(list+0x1c)!=children.version||!rr_il_dialog_live(walk))break;
        rr_il_visit(walk,children.values[i],depth+1);
    }
}
static int rr_il_tick(RR_IL_STATE* s,uint64_t game,uint64_t global,uint64_t module,uint32_t pid,int enabled){
    if(!s)return 0;
    if(!enabled||!pid||!u_is(game,"Game")||!u_is(global,"GlobalModel")){memset(s,0,sizeof(*s));return 0;}
    if(s->pid!=pid||s->module!=module||s->game!=game){memset(s,0,sizeof(*s));s->pid=pid;s->module=module;s->game=game;s->index=-1;}
    if(!s->checked){s->supported=rr_il_supported(module);s->checked=1;}
    if(!s->supported)return -1;
    RR_IL_LIST roots;uint64_t list=rr_u64(game+0x20),screen_model=rr_u64(global+0xA0);
    if(!u_is(screen_model,"ScreensModel")||!rr_il_list(list,&roots))return 0;
    if(s->list!=list||s->items!=roots.items||s->version!=roots.version||s->index<0||s->index>=roots.count||roots.values[s->index]!=s->screens){
        s->screens=0;s->index=-1;s->list=list;s->items=roots.items;s->version=roots.version;
        for(int i=0;i<roots.count;++i)if(u_is(roots.values[i],"Game.Screens.ScreensUpdater")&&rr_u64(roots.values[i]+0x18)==screen_model){s->screens=roots.values[i];s->index=i;break;}
    }
    if(!u_is(s->screens,"Game.Screens.ScreensUpdater")||rr_u64(s->screens+0x18)!=screen_model)return 0;
    uint64_t dictionary=rr_u64(s->screens+0x20),entries=rr_u64(dictionary+0x18),capacity=0;
    int count=-1,version=-1;
    if(!PL(dictionary)||!PL(entries)||!rr_read(dictionary+0x20,&count,4)||count<0||count>64||
       !rr_read(dictionary+0x24,&version,4)||!rr_read(entries+0x18,&capacity,8)||capacity<(unsigned)count||capacity>1024)return 0;
    unsigned char items[64][32];if(count&&!rr_read(entries+0x20,items,(size_t)count*32))return 0;
    RR_IL_WALK walk={s->screens,0,0,dictionary,entries,version,RR_IL_BUDGET,0};
    for(int i=0;i<count&&walk.budget>0;++i){
        int hash;uint64_t dialog,updater;memcpy(&hash,items[i],4);memcpy(&dialog,items[i]+8,8);memcpy(&updater,items[i]+16,8);
        if(hash<0||!u_is(dialog,"Game.Battle.Inventory.InventoryDialogModel"))continue;
        walk.dialog=dialog;walk.current=rr_u64(dialog+0x18);
        if(!PL(walk.current)||!rr_il_dialog_live(&walk)||rr_u64(game+0x20)!=list||
           rr_u64(s->screens+0x20)!=dictionary||rr_u64(dictionary+0x18)!=entries||rr_i32(dictionary+0x24)!=version)continue;
        rr_il_visit(&walk,updater,0);
    }
    return walk.completed;
}
#endif
