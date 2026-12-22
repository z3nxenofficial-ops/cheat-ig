/* Typed, bounded read-only nearby-loot and inventory traversal. Generic
   List/ReferenceMapData and packed InventorySlot layouts are runtime checked. */
#ifndef RR_AUTOLOOT_READ_H
#define RR_AUTOLOOT_READ_H
#include <stdlib.h>
#include "rr_autoloot.h"
#include "rr_mem.h"
#include "rr_unity.h"
#include "robrun_offsets.h"
#include "robrun_sdk_offsets.h"
typedef uint64_t (*RR_AL_DELEGATE)(uint64_t,int,const char*);
static int rr_al_class(uint64_t klass,const char* expected){char name[96];return PL(klass)&&u_class_name(klass,name,sizeof(name))&&!strcmp(name,expected);}
static uint64_t rr_al_static(uint64_t module,uint32_t hint,const char* name){
    uint64_t klass=rr_u64(module+hint);return rr_al_class(klass,name)?rr_u64(klass+U_CLASS_STATIC):0;
}
static int rr_al_list(uint64_t list,uint64_t* array,int* count,int max){
    uint64_t length=0;
    if(!u_is(list,"List`1")||!rr_read(list+U_LIST_SIZE,count,4)||*count<0||*count>max)return 0;
    *array=rr_u64(list+U_LIST_ITEMS);
    return PL(*array)&&rr_read(*array+U_ARR_LEN,&length,8)&&length>=(uint64_t)*count&&length<=(uint64_t)max*2;
}
static int rr_al_size(uint64_t item,int* width,int* height,int* stack){
    unsigned char stackable=255;int size[2];
    if(!u_is(item,"InventoryItemDescription")||!rr_read(item+RR_OFF_AL_ITEM_SIZE,size,8)||
       !rr_read(item+RR_OFF_AL_ITEM_STACK,stack,4)||!rr_read(item+RR_OFF_AL_ITEM_STACKABLE,&stackable,1)||
       size[0]<1||size[0]>16||size[1]<1||size[1]>16||*stack<1||*stack>100000000||stackable>1)return 0;
    *width=size[0];*height=size[1];if(!stackable)*stack=1;return 1;
}
static int rr_al_inventory(uint64_t module,uint64_t character,RR_AL_INVENTORY* out){
    memset(out,0,sizeof(*out));
    uint64_t data=rr_u64(character+RR_OFF_CHAR_DATA),priv=rr_u64(data+RR_OFF_AL_PRIVATE_DATA);
    uint64_t items=rr_u64(priv+RR_OFF_AL_INV_ITEMS),inventory=rr_u64(items+RR_OFF_AL_INVENTORY);
    uint64_t description=rr_u64(inventory+RR_OFF_AL_INV_DESC);
    if(!u_is(data,"BattleCharacterData")||!u_is(priv,"BattleCharacterPrivateData")||!u_is(items,"InventoryItemsData")||
       !u_is(inventory,"InventoryData")||!u_is(description,"InventoryCellsSizeDescription")||
       !rr_read(description+RR_OFF_AL_INV_WIDTH,&out->w,4)||!rr_read(description+RR_OFF_AL_INV_HEIGHT,&out->h,4)||
       out->w<1||out->h<1||out->w>32||out->h>32||out->w*out->h>RR_AL_CELLS)return 0;
    uint64_t list=rr_u64(inventory+0x18),array=0;int count=0;
    if(!rr_al_list(list,&array,&count,RR_AL_CELLS)||count!=out->w*out->h)return 0;
    uint64_t slot[RR_AL_CELLS];uint32_t raw[RR_AL_CELLS];
    if(!rr_read(array+U_ARR_DATA,slot,(size_t)count*8))return 0;
    uint64_t packed=rr_al_static(module,RR_SF_INVENTORYSLOT,"InventorySlot");
    uint32_t item_shift=32,item_mask=0,payload_shift=32,payload_mask=0,durability_shift=32,durability_mask=0;
    if(!PL(packed)||!rr_read(packed+0x14,&item_shift,4)||!rr_read(packed+0x20,&item_mask,4)||
       !rr_read(packed+0x10,&payload_shift,4)||!rr_read(packed+0x1c,&payload_mask,4)||
       !rr_read(packed+0x0c,&durability_shift,4)||!rr_read(packed+0x18,&durability_mask,4)||
       item_shift>31||payload_shift>31||durability_shift>31||!durability_mask||!item_mask||item_mask>65535||!payload_mask)return 0;
    uint64_t globals=rr_al_static(module,RR_SF_GAMEMODELS,"GameModels"),references=rr_u64(globals);
    if(!u_is(references,"References"))return 0;
    uint64_t catalog=rr_u64(references+RR_OFF_AL_REFERENCES_ITEMS),catalog_array=0;int catalog_count=0;
    if((!u_is(catalog,"Enum`1")&&!u_is(catalog,"ReadOnlyEnum`1"))||
       !rr_al_list(rr_u64(catalog+0x10),&catalog_array,&catalog_count,65536))return 0;
    out->count=count;out->signature=1469598103934665603ULL;
    for(int i=0;i<count;++i){
        if(!u_is(slot[i],"InventorySlotData")||!rr_read(slot[i]+0x18,&raw[i],4))return 0;
        out->signature^=raw[i];out->signature*=1099511628211ULL;
        unsigned code=(raw[i]>>item_shift)&item_mask;if(!code)continue;
        if(code>(unsigned)catalog_count)return 0;
        RR_AL_SLOT* s=&out->slot[i];s->item=rr_u64(catalog_array+U_ARR_DATA+(uint64_t)(code-1)*8);
        s->raw=raw[i];s->payload=(raw[i]>>payload_shift)&payload_mask;s->durability=(raw[i]>>durability_shift)&durability_mask;
        if(!rr_al_size(s->item,&s->w,&s->h,&s->max_stack)||rr_i32(s->item+0x18)!=(int)code-1)return 0;
        s->stack=s->max_stack==1?1:(int)((raw[i]>>payload_shift)&payload_mask);
        if(s->stack<1||s->stack>s->max_stack)return 0;
    }
    for(int i=0;i<count;++i){uint32_t check=0;if(!rr_read(slot[i]+0x18,&check,4)||check!=raw[i])return 0;}
    if(rr_u64(list+U_LIST_ITEMS)!=array||rr_i32(list+U_LIST_SIZE)!=count||rr_u64(inventory+RR_OFF_AL_INV_DESC)!=description||
       rr_u64(priv+RR_OFF_AL_INV_ITEMS)!=items||rr_u64(character+RR_OFF_CHAR_DATA)!=data)return 0;
    return 1;
}
static int rr_al_cash(const char* name){
    /* Explicit internal cash family, not a substring matching cash-themed gear. */
    if(strcmp(name,"cash")&&strncmp(name,"cash_",5))return 0;
    if(!strcmp(name,"cash"))return 1;
    for(const char* p=name+5;*p;++p)if(*p<'0'||*p>'9')return 0;
    return name[5]!=0;
}
static int rr_al_commands(uint64_t module,int kind,uint64_t* start,uint64_t* stop){
    uint64_t sf=rr_al_static(module,RR_SF_USEENTITYCOMMANDDESCRIPTION,"UseEntityCommandDescription");
    if(!PL(sf))return 0;
    *start=rr_u64(sf+(kind==2?0x78:0x48));*stop=rr_u64(sf+(kind==2?0x80:0x50));
    char name[80];
    if(!u_is(*start,"UseEntityCommandDescription")||!u_is(*stop,"UseEntityCommandDescription")||*start==*stop||
       !u_string(rr_u64(*start+0x10),name,sizeof(name))||!name[0])return 0;
    return 1;
}
/* CostItemDescriptionFunc is a delegate, including for free world loot.
   Build 26726105 uses the shared null-return delegate at this RVA. Verify
   both its identity and complete native body; an unknown callback is not free. */
#include "rr_native_offsets.h"
#define RR_AL_NULL_COST_RVA RR_NATIVE_NULL_COST
static int rr_al_cost_is_free(uint64_t module,uint64_t func){
    if(!func)return 1;
    uint64_t method=0;unsigned char code[3];
    return u_is(func,"Func`1")&&rr_read(func+0x10,&method,8)&&method==module+RR_AL_NULL_COST_RVA&&
           rr_read(method,code,sizeof(code))&&code[0]==0x33&&code[1]==0xc0&&code[2]==0xc3;
}
/* Nearest items only. Distance is tested before resolving item delegates. */
static int rr_al_read_items(uint64_t module,uint64_t world,RR_V3 origin,int range_cm,
                            const RR_AL_INVENTORY* inventory,RR_AL_DELEGATE value,RR_AL_ITEM* out){
    float distances[RR_AL_MAX];int total=0;float limit=range_cm*.01f;limit*=limit;
    for(int kind=0;kind<3;++kind){
        unsigned offset=kind==0?RR_OFF_AL_STATIC_LOOT:kind==1?RR_OFF_AL_RANDOM_LOOT:RR_OFF_AL_NODES;
        uint64_t dict=rr_u64(world+offset),array=0,length=0;int count=0,version=0;
        if(!u_is(dict,"Dictionary`2")||!rr_read(dict+0x20,&count,4)||count<0||count>16384||!rr_read(dict+0x2c,&version,4))return -1;
        if(!count)continue;array=rr_u64(dict+0x18);
        if(!PL(array)||!rr_read(array+0x18,&length,8)||length<(uint64_t)count||length>32768)return -1;
        /* Read the table once instead of one driver request per entry. */
        unsigned char* entries=(unsigned char*)malloc((size_t)count*24);if(!entries)return -1;
        int read_ok=1;size_t bytes=(size_t)count*24;
        for(size_t at=0;at<bytes;){size_t part=bytes-at;if(part>61440)part=61440;
            if(!rr_read(array+0x20+at,entries+at,part)){read_ok=0;break;}at+=part;}
        if(!read_ok){free(entries);return -1;}
        for(int i=0;i<count;++i){
            unsigned char* e=entries+i*24;int32_t next,id;uint64_t obj;
            memcpy(&next,e+4,4);memcpy(&id,e+8,4);memcpy(&obj,e+16,8);
            if(next < -1||id<0||!PL(obj)||!u_is(obj,kind==0?"StaticLootObjectModel":kind==1?"RandomLootObjectModel":"LootNodeModel"))continue;
            uint64_t desc=rr_u64(obj+(kind==0?RR_OFF_AL_STATIC_DESC:kind==1?RR_OFF_AL_RANDOM_DESC:0x10));
            RR_AL_ITEM item={0};item.object=obj;item.id=id;item.kind=kind;item.count=1;
            if(!u_is(desc,kind==0?"StaticLootObjectDescription":kind==1?"RandomLootObjectDescription":"LocationLootNodeDescription")||
               rr_i32(desc+0x20)!=id||!rr_read(desc+(kind==0?RR_OFF_AL_STATIC_POS:kind==1?RR_OFF_AL_RANDOM_POS:0x38),&item.pos,sizeof(item.pos)))continue;
            RR_V3 d={item.pos.x-origin.x,item.pos.y-origin.y,item.pos.z-origin.z};float distance=d.x*d.x+d.y*d.y+d.z*d.z;
            if(!isfinite(distance)||distance>limit)continue;
            uint64_t flag=rr_u64(obj+(kind==2?0x30:RR_OFF_AL_TAKEN));
            if(kind==2){if(!u_is(flag,"PrimitiveModel`1"))continue;flag=rr_u64(flag+0x10);}
            unsigned char taken=255;if(!u_is(flag,"BoolData")||!rr_read(flag+0x18,&taken,1)||taken!=0)continue;
            uint64_t loot=0;
            if(kind==0)loot=value(rr_u64(desc+RR_OFF_AL_STATIC_ITEM),0,NULL);
            else if(kind==1){uint64_t ref=rr_u64(obj+RR_OFF_AL_RANDOM_ITEM);if(!u_is(ref,"ReferenceData`1"))continue;loot=rr_u64(ref+0x18);}
            else loot=value(rr_u64(desc+0x30),0x18,"<>c__DisplayClass46_0");
            if(!u_is(loot,kind==2?"LootNodeLootDescription":"LootObjectItemDescription"))continue;
            if(kind==2){
                item.item=value(rr_u64(loot+0x30),0x10,"<>c__DisplayClass3_0");item.take_ms=1500;
                if(!rr_read(loot+0x28,&item.count,4)||item.count<1)continue;
            }else{
                /* Priced world items are never purchased automatically. */
                uint64_t cost=0;if(!rr_read(loot+RR_OFF_AL_LOOT_COST,&cost,8)||!rr_al_cost_is_free(module,cost))continue;
                item.item=value(rr_u64(loot+RR_OFF_AL_LOOT_ITEM),0,NULL);
                if(!rr_read(loot+RR_OFF_AL_LOOT_COUNT,&item.count,4)||!rr_read(loot+RR_OFF_AL_LOOT_TIME,&item.take_ms,4))continue;
            }
            if(item.count<1||item.count>100000000||item.take_ms<0||item.take_ms>30000||
               !rr_al_size(item.item,&item.w,&item.h,&item.stack)||!rr_read(item.item+RR_OFF_AL_ITEM_RARITY,&item.rarity,4)||
               item.rarity<0||item.rarity>6||!u_string(rr_u64(item.item+0x10),item.name,sizeof(item.name)))continue;
            item.cash=rr_al_cash(item.name);
            if(!rr_al_commands(module,kind,&item.start,&item.stop))continue;
            item.space=rr_al_fits(inventory,&item);
            int at=total;
            if(total==RR_AL_MAX){at=0;for(int j=1;j<total;++j)if(distances[j]>distances[at])at=j;if(distance>=distances[at])continue;}
            else ++total;
            out[at]=item;distances[at]=distance;
        }
        free(entries);
        if(rr_u64(world+offset)!=dict||rr_u64(dict+0x18)!=array||rr_i32(dict+0x20)!=count||rr_i32(dict+0x2c)!=version)return -1;
    }
    for(int i=1;i<total;++i)for(int j=i;j>0&&distances[j]<distances[j-1];--j){
        RR_AL_ITEM swap=out[j];out[j]=out[j-1];out[j-1]=swap;
        float dist=distances[j];distances[j]=distances[j-1];distances[j-1]=dist;
    }
    return total;
}
#endif
