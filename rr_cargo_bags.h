/* Read-only cargo / dropped bags; managed fields rechecked on SDK build 26726105.
 * _cargos +C8 contains only dropped CargoModel. Spawned cargo lives in
 * _buildings +190 -> BuildingModel.Static/RandomCargos +A8/+B0 -> _models +10.
 * Building cargo dictionary keys are references, not integer entity IDs. */
#ifndef RR_CARGO_BAGS_H
#define RR_CARGO_BAGS_H
#include "rr_game.h"
#include "rr_mem.h"
#include "rr_unity.h"
#include "rr_cargo_filter.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
static int rr_cb_point_valid(RR_V3 p){return isfinite(p.x)&&isfinite(p.y)&&isfinite(p.z)&&fabsf(p.x)<500000&&fabsf(p.y)<500000&&fabsf(p.z)<500000;}
typedef struct {uint64_t dict,entries;int count,version;} RR_CB_DICT;
static int rr_cb_dict(uint64_t dict,RR_CB_DICT* d){
    memset(d,0,sizeof(*d));d->dict=dict;uint64_t length=0;
    if(!u_is(dict,"Dictionary`2")||!rr_read(dict+0x20,&d->count,4)||d->count<0||d->count>8192||!rr_read(dict+0x2C,&d->version,4))return 0;
    if(!d->count)return 1;d->entries=rr_u64(dict+0x18);
    return PL(d->entries)&&rr_read(d->entries+0x18,&length,8)&&length>=(uint64_t)d->count&&length<=16384;
}
static int rr_cb_same(const RR_CB_DICT* d){return rr_i32(d->dict+0x20)==d->count&&rr_i32(d->dict+0x2C)==d->version&&(!d->count||rr_u64(d->dict+0x18)==d->entries);}
typedef struct {RR_CARGO_BAG* out;int capacity,count,examined;float distances[128];RR_V3 origin;const BR_Config* cfg;RR_CARGO_TYPE* types;int ntypes;} RR_CB_SCAN;
static int rr_cb_description(uint64_t description,RR_CARGO_BAG* marker){
    if(!u_is(description,"CargoDescription")||!rr_read(description+0x20,&marker->rarity,4)||marker->rarity<0||marker->rarity>6||
       !u_string(rr_u64(description+0x10),marker->name,sizeof(marker->name))||!marker->name[0])return 0;
    marker->type_key=rr_cargo_type_key(marker->name);
    for(int j=0;marker->name[j];++j)if((unsigned char)marker->name[j]<32)marker->name[j]=' ';
    return 1;
}
static void rr_cb_add(RR_CB_SCAN* s,const RR_CARGO_BAG* marker){
    if(marker->kind==RR_WORLD_CARGO){
        if(s->types&&s->ntypes<128){int found=0;for(int i=0;i<s->ntypes;++i)if(s->types[i].key==marker->type_key)found=1;
            if(!found){s->types[s->ntypes].key=marker->type_key;snprintf(s->types[s->ntypes++].name,64,"%s",marker->name);}}
        /* Filter before nearest selection so common cargo cannot crowd out rare cargo. */
        if(!rr_cargo_matches(s->cfg,marker->rarity,marker->type_key))return;
    }
    for(int i=0;i<s->count;++i)if(s->out[i].id==marker->id&&s->out[i].source==marker->source)return;
    RR_V3 delta={marker->pos.x-s->origin.x,marker->pos.y-s->origin.y,marker->pos.z-s->origin.z};float score=delta.x*delta.x+delta.y*delta.y+delta.z*delta.z;if(!isfinite(score))return;
    int at=s->count;if(at==s->capacity){at=0;for(int i=1;i<s->count;++i)if(s->distances[i]>s->distances[at])at=i;if(score>=s->distances[at])return;}else ++s->count;
    s->out[at]=*marker;s->distances[at]=score;
}
static uint64_t rr_cb_static_description(uint64_t func){
    if(!u_is(func,"Func`1"))return 0;uint64_t target=rr_u64(func+0x20);
    /* LocationStaticCargoDescription.New captures its supplied cargo directly. */
    if(u_is(target,"<>c__DisplayClass12_0"))return rr_u64(target+0x10);
    /* Enum<T>.GetByIndex closure, also used by reference serializers. */
    if(!u_is(target,"<>c__DisplayClass5_0`1"))return 0;
    uint64_t en=rr_u64(target+0x10),list=u_is(en,"Enum`1")?rr_u64(en+0x10):0;
    int index=rr_i32(target+0x18),count=rr_i32(list+0x18);uint64_t array=rr_u64(list+0x10);
    if(!u_is(list,"List`1")||count<0||count>4096||index<0||index>=count||rr_u64(array+0x18)<(uint64_t)count)return 0;
    return rr_u64(array+0x20+(uint64_t)index*8);
}
static int rr_cb_dropped(uint64_t world,int kind,RR_CB_SCAN* s){
    unsigned off=kind==RR_WORLD_CARGO?0xC8:0x38,id_off=kind==RR_WORLD_CARGO?0x18:0x10,pos_off=kind==RR_WORLD_CARGO?0x38:0x28;
    const char* klass=kind==RR_WORLD_CARGO?"CargoModel":"LootModel";RR_CB_DICT d;
    if(!rr_cb_dict(rr_u64(world+off),&d))return -1;
    for(int i=0;i<d.count;++i){
        unsigned char row[24];int32_t id,next,object_id;uint64_t object;if(!rr_read(d.entries+0x20+(uint64_t)i*24,row,24))return -1;
        memcpy(&next,row+4,4);memcpy(&id,row+8,4);memcpy(&object,row+16,8);
        if(next < -1||id<0||!u_is(object,klass)||!rr_read(object+id_off,&object_id,4)||object_id!=id)continue;
        uint64_t pos=rr_u64(object+pos_off);RR_CARGO_BAG marker={0};marker.id=id;marker.kind=kind;
        if((!u_is(pos,"InteractPositionModel")&&!u_is(pos,"PositionModel"))||!rr_read(pos+0x10,&marker.pos,sizeof(marker.pos))||!rr_cb_point_valid(marker.pos))continue;
        if(kind==RR_WORLD_CARGO&&!rr_cb_description(rr_u64(object+0x28),&marker))continue;
        if(rr_u64(object+pos_off)!=pos||!u_is(object,klass)||rr_i32(object+id_off)!=id)continue;
        rr_cb_add(s,&marker);
    }
    return rr_u64(world+off)==d.dict&&rr_cb_same(&d)?1:-1;
}
static int rr_cb_buildings(uint64_t world,RR_CB_SCAN* s){
    RR_CB_DICT buildings;if(!rr_cb_dict(rr_u64(world+0x190),&buildings))return -1;
    for(int i=0;i<buildings.count;++i){
        unsigned char row[24];int32_t id,next;uint64_t building;
        if(!rr_read(buildings.entries+0x20+(uint64_t)i*24,row,24))return -1;
        memcpy(&next,row+4,4);memcpy(&id,row+8,4);memcpy(&building,row+16,8);
        if(next < -1||id<0||!u_is(building,"BuildingModel")||rr_i32(building+0x38)!=id)continue;
        for(int kind=0;kind<2;++kind){
            unsigned group_off=kind?0xB0:0xA8;uint64_t group=rr_u64(building+group_off);RR_CB_DICT models;
            if(!u_is(group,kind?"BuildingRandomCargosModel":"BuildingStaticCargosModel")||!rr_cb_dict(rr_u64(group+0x10),&models))continue;
            for(int j=0;j<models.count;++j){
                if(++s->examined>16384)return -1;
                unsigned char entry[24];uint64_t key,model;if(!rr_read(models.entries+0x20+(uint64_t)j*24,entry,24))return -1;
                memcpy(&next,entry+4,4);memcpy(&key,entry+8,8);memcpy(&model,entry+16,8);
                if(next < -1||!u_is(model,kind?"BuildingRandomCargoModel":"BuildingStaticCargoModel"))continue;
                uint64_t desc=rr_u64(model+0x18),data=rr_u64(model+0x10),cargo=0;
                RR_CARGO_BAG marker={0};marker.source=kind+1;marker.kind=RR_WORLD_CARGO;
                if(desc!=key||!u_is(desc,kind?"LocationRandomCargoDescription":"LocationStaticCargoDescription")||
                   !rr_read(desc+0x20,&marker.id,4)||marker.id<0||!rr_read(desc+0x24,&marker.pos,sizeof(marker.pos))||!rr_cb_point_valid(marker.pos))continue;
                if(kind){if(!u_is(data,"RandomCargoData"))continue;cargo=rr_u64(data+0x18);}
                else {unsigned char taken=255;if(!u_is(data,"BoolData")||!rr_read(data+0x18,&taken,1)||taken!=0)continue;cargo=rr_cb_static_description(rr_u64(desc+0x30));}
                if(!rr_cb_description(cargo,&marker)||rr_u64(model+0x18)!=desc||rr_u64(model+0x10)!=data)continue;
                if(kind&&rr_u64(data+0x18)!=cargo)continue;
                if(!kind){unsigned char taken=255;if(!rr_read(data+0x18,&taken,1)||taken!=0)continue;}
                rr_cb_add(s,&marker);
            }
            if(rr_u64(building+group_off)!=group||rr_u64(group+0x10)!=models.dict||!rr_cb_same(&models))return -1;
        }
    }
    return rr_u64(world+0x190)==buildings.dict&&rr_cb_same(&buildings)?1:-1;
}
/* -1 unavailable/mutated; 0 valid empty. Optional catalogue is unfiltered. */
static int rr_cb_read_filtered(uint64_t world,int kind,RR_V3 origin,RR_CARGO_BAG* out,int capacity,const BR_Config* cfg,RR_CARGO_TYPE* types,int* ntypes){
    if(ntypes)*ntypes=0;
    if(!out||capacity<1||capacity>128||(kind!=RR_WORLD_CARGO&&kind!=RR_WORLD_BAG)||!rr_cb_point_valid(origin)||!u_is(world,"WorldEntitiesModel"))return -1;
    RR_CB_SCAN scan={0};scan.out=out;scan.capacity=capacity;scan.origin=origin;scan.cfg=cfg;scan.types=types;
    int dropped=rr_cb_dropped(world,kind,&scan);if(dropped<0){scan.count=scan.ntypes=0;}
    int buildings=kind==RR_WORLD_CARGO?rr_cb_buildings(world,&scan):0;
    if((kind==RR_WORLD_BAG&&dropped<0)||(dropped<0&&buildings<0)||
       (kind==RR_WORLD_CARGO&&buildings<0&&u_is(rr_u64(world+0x190),"Dictionary`2"))||!u_is(world,"WorldEntitiesModel"))return -1;
    if(ntypes)*ntypes=scan.ntypes;return scan.count;
}
static int rr_cb_read(uint64_t world,int kind,RR_V3 origin,RR_CARGO_BAG* out,int capacity){return rr_cb_read_filtered(world,kind,origin,out,capacity,NULL,NULL,NULL);}
#endif
