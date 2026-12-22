#ifndef RR_CARGO_FILTER_H
#define RR_CARGO_FILTER_H
#include "menu_bridge.h"
#include <stdint.h>
#include <stddef.h>
static int rr_cargo_catalog_index(int type){for(int i=0;i<RR_CARGO_COUNT;++i)if(rr_cargo_catalog[i].key==type)return i;return -1;}
static const size_t rr_cargo_setting_offsets[]={
#define RR_CARGO_OFFSET(field,initial,minimum,maximum) offsetof(BR_Config,field),
    RR_CARGO_SETTINGS(RR_CARGO_OFFSET)
#undef RR_CARGO_OFFSET
};
static int rr_cargo_item_enabled(const BR_Config* c,int index){return index>=0&&index<RR_CARGO_COUNT?*(const int*)((const unsigned char*)c+rr_cargo_setting_offsets[index]):0;}
static const size_t rr_item_setting_offsets[]={
#define RR_ITEM_OFFSET(field,initial,minimum,maximum) offsetof(BR_Config,field),
    RR_ITEM_SETTINGS(RR_ITEM_OFFSET)
#undef RR_ITEM_OFFSET
};
static int rr_item_catalog_index(int key){for(int i=0;i<RR_ITEM_COUNT;++i)if(rr_item_catalog[i].key==key)return i;return -1;}
static int rr_item_enabled(const BR_Config* c,int index){return c&&index>=0&&index<RR_ITEM_COUNT?*(const int*)((const unsigned char*)c+rr_item_setting_offsets[index]):0;}
/* Stable per SDK ID string, independent of collection order and runtime index. */
static int rr_cargo_type_key(const char* name){uint32_t hash=2166136261u;for(;*name;++name){hash^=(unsigned char)*name;hash*=16777619u;}return (int)(hash&0x7FFFFFFFu)?(int)(hash&0x7FFFFFFFu):1;}
static int rr_cargo_matches(const BR_Config* c,int rarity,int type){
    if(!c)return 1;
    if(c->cargo_mode)return rr_cargo_item_enabled(c,rr_cargo_catalog_index(type));
    if(c->cargo_type&&c->cargo_type!=type)return 0;
    switch(rarity){
        case 0:return c->cargo_tier_none;case 1:return c->cargo_tier_common;
        case 2:return c->cargo_tier_uncommon;case 3:return c->cargo_tier_rare;
        case 4:return c->cargo_tier_epic;case 5:return c->cargo_tier_legendary;
        case 6:return c->cargo_tier_exotic;default:return 0;
    }
}
static int rr_item_matches(const BR_Config* c,int rarity,int key){
    if(!c)return 1;
    return c->cargo_mode?rr_item_enabled(c,rr_item_catalog_index(key)):rr_cargo_matches(c,rarity,0);
}
#endif
