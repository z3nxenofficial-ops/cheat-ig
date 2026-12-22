/* Read only the active client's actual party and clan-battle teams. Clan tags,
   role, posture and vehicle occupancy are never used to infer these groups. */
#ifndef RR_SOCIAL_READ_H
#define RR_SOCIAL_READ_H
#include <string.h>
#include "rr_game.h"
#include "rr_mem.h"
#include "rr_unity.h"
#include "robrun_sdk_offsets.h"
typedef struct {int32_t entity;int local;uint64_t slot;int64_t public_id;} RR_SOCIAL_SUBJECT;
/* Runtime Dictionary<64-bit-key,reference> and <reference,reference> use
   24-byte entries. Version follows used-count in this supported IL2CPP build. */
#define RR_SOCIAL_ENTRY_SIZE 24u
#define RR_SOCIAL_VALUE_OFFSET 0x18u
typedef struct {uint64_t key,value;} RR_SOCIAL_PAIR;
static int rr_social_public_id_data(uint64_t value){return u_is(value,"PublicIdData")||u_is(value,"LongData");}
static int rr_social_dictionary(uint64_t dict,int limit,RR_SOCIAL_PAIR* pairs,int* count){
    unsigned char header[16],after[16],raw[RR_MAX_PLAYERS*RR_SOCIAL_ENTRY_SIZE];
    uint64_t array;int32_t used,capacity;
    *count=0;
    if(limit<1||limit>RR_MAX_PLAYERS||!u_is(dict,"Dictionary`2")||
       !rr_read(dict+U_DICT_ENTRIES,header,sizeof(header)))return 0;
    memcpy(&array,header,8);memcpy(&used,header+8,4);
    if(used<0||used>limit)return 0;
    if(!used)return 1;
    if(!PL(array)||!rr_read(array+U_ARR_LEN,&capacity,4)||capacity<used||capacity>4096||
       !rr_read(array+U_ARR_DATA,raw,(size_t)used*RR_SOCIAL_ENTRY_SIZE)||
       !rr_read(dict+U_DICT_ENTRIES,after,sizeof(after))||memcmp(header,after,sizeof(header)))return 0;
    for(int i=0;i<used;++i){
        const unsigned char* e=raw+(size_t)i*RR_SOCIAL_ENTRY_SIZE;int32_t hash;
        memcpy(&hash,e,4);if(hash<0)continue;
        RR_SOCIAL_PAIR pair;memcpy(&pair.key,e+8,8);memcpy(&pair.value,e+16,8);
        if(!PL(pair.value))continue;
        pairs[(*count)++]=pair;
    }
    return 1;
}
static int rr_social_party_public_id(uint64_t member,int64_t* id){
    *id=0;
    if(!u_is(member,"PartyMemberModel"))return 0;
    uint64_t data=rr_u64(member+RR_OFF_PARTY_MEMBER_DATA);
    if(!u_is(data,"PartyMemberData"))return 0;
    uint64_t value=rr_u64(data+RR_OFF_PARTY_MEMBER_PUBLIC_ID);
    return rr_social_public_id_data(value)&&rr_read(value+RR_SOCIAL_VALUE_OFFSET,id,8)&&*id>0;
}
static void rr_social_party(uint64_t battle,const RR_SOCIAL_SUBJECT* subjects,int count,unsigned* flags){
    int local=-1;for(int i=0;i<count;++i)if(subjects[i].local){local=i;break;}
    if(local<0||subjects[local].public_id<=0)return;
    uint64_t access=rr_u64(battle+RR_OFF_BATTLE_PARTY_ACCESS);
    if(!u_is(access,"ClientPartyMemberAccessModel"))return;
    uint64_t party=rr_u64(access+RR_OFF_CLIENT_PARTY_MODEL);unsigned char has=0;
    if(!u_is(party,"PartyModel")||!rr_read(party+RR_OFF_PARTY_HAS_PARTY,&has,1)||has!=1)return;
    int64_t player_id=0;
    if(!rr_social_party_public_id(rr_u64(party+RR_OFF_PARTY_PLAYER_MEMBER),&player_id)||player_id!=subjects[local].public_id)return;
    RR_SOCIAL_PAIR pairs[RR_MAX_PLAYERS];int n=0,local_present=0;
    if(!rr_social_dictionary(rr_u64(party+RR_OFF_PARTY_ACTUAL_MEMBERS),64,pairs,&n))return;
    int64_t verified[64];int nv=0;
    for(int i=0;i<n;++i){
        int64_t id=0;if(!rr_social_party_public_id(pairs[i].value,&id)||(uint64_t)id!=pairs[i].key)continue;
        verified[nv++]=id;if(id==player_id)local_present=1;
    }
    if(!local_present)return;
    for(int i=0;i<count;++i)if(!subjects[i].local&&subjects[i].public_id>0)
        for(int j=0;j<nv;++j)if(subjects[i].public_id==verified[j]){flags[i]|=RR_REL_PARTY;break;}
}
static void rr_social_teams(uint64_t battle,const RR_SOCIAL_SUBJECT* subjects,int count,unsigned* flags){
    int local=-1;for(int i=0;i<count;++i)if(subjects[i].local){local=i;break;}
    if(local<0||!u_is(subjects[local].slot,"BattleCharacterSlotDescription"))return;
    uint64_t cache=rr_u64(battle+RR_OFF_BATTLE_TEAM_CACHE);
    if(!u_is(cache,"ClanBattleTeamsCacheModel"))return;
    unsigned membership[RR_MAX_PLAYERS]={0},local_sides=0;
    const unsigned offsets[]={RR_OFF_TEAM_ATTACKERS,RR_OFF_TEAM_DEFENDERS};
    for(int side=0;side<2;++side){
        uint64_t members=rr_u64(cache+offsets[side]);RR_SOCIAL_PAIR pairs[RR_MAX_PLAYERS];int n=0;
        if(!u_is(members,"ClanBattleTeamMembersModel")||
           !rr_social_dictionary(rr_u64(members+RR_OFF_TEAM_MEMBERS_BY_SLOT),RR_MAX_PLAYERS,pairs,&n))continue;
        for(int j=0;j<n;++j){
            if(!u_is(pairs[j].key,"BattleCharacterSlotDescription")||!u_is(pairs[j].value,"ClanBattleMemberModel"))continue;
            uint64_t data=rr_u64(pairs[j].value+RR_OFF_TEAM_MEMBER_DATA);
            if(!u_is(data,"ClanBattleMemberData"))continue;
            uint64_t ref=rr_u64(data+RR_OFF_TEAM_MEMBER_SLOT);
            if(!u_is(ref,"ReferenceData`1")||rr_u64(ref+RR_SOCIAL_VALUE_OFFSET)!=pairs[j].key)continue;
            if(pairs[j].key==subjects[local].slot)local_sides|=1u<<side;
            for(int i=0;i<count;++i)if(subjects[i].slot==pairs[j].key)membership[i]|=1u<<side;
        }
    }
    if(local_sides!=1&&local_sides!=2)return;
    for(int i=0;i<count;++i)if(!subjects[i].local&&membership[i]==local_sides)flags[i]|=RR_REL_TEAM;
}
static int rr_social_read(uint64_t model,uint64_t entities,uint64_t world,
    const RR_SOCIAL_SUBJECT* subjects,int count,unsigned* flags){
    if(!subjects||!flags||count<0||count>RR_MAX_PLAYERS)return 0;
    memset(flags,0,(size_t)count*sizeof(*flags));
    if(!PL(world)||!u_is(model,"BattleModel")||rr_u64(model+RR_OFF_BATTLE_ENTITIES)!=entities||
       rr_u64(entities+RR_OFF_BATTLE_WORLD)!=world)return 0;
    rr_social_party(model,subjects,count,flags);rr_social_teams(model,subjects,count,flags);
    if(rr_u64(model+RR_OFF_BATTLE_ENTITIES)!=entities||rr_u64(entities+RR_OFF_BATTLE_WORLD)!=world){
        memset(flags,0,(size_t)count*sizeof(*flags));return 0;
    }
    return 1;
}
#endif
