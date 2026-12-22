/* Local cosmetic overrides. Vehicle refresh uses a scene-update dispatcher;
   the input dispatcher, ownership and server-side physics stay unchanged. */
#include "rr_skin_data.h"
#include "rr_skin_revision.h"
#include "rr_skin_viewlocal.h"
#include "rr_skin_weaponlocal.h"
#include "rr_vehicle_refresh.h"
#include "rr_weapon.h"
#include "rr_module.h"

static int skin_weapon_model_index(const char* id){
    char base[96];strncpy_s(base,sizeof(base),id,_TRUNCATE);
    char* module=strstr(base,"_m"),*skin=strstr(base,"_s_");
    if(module&&(!skin||module<skin))*module=0;else if(skin)*skin=0;
    return rr_weapon_find(base);
}
static int skin_saved_weapon(const BR_Config* c,uint64_t character){
    static DWORD checked;static int loaded,has_file,selections[RR_WEAPON_ICON_COUNT];
    DWORD now=GetTickCount();
    if(!loaded||now-checked>=1000){
        loaded=1;checked=now;has_file=0;for(int i=0;i<RR_WEAPON_ICON_COUNT;++i)selections[i]=-1;
        wchar_t base[MAX_PATH],path[MAX_PATH];char profile[64]={0};
        if(rr_config_base(base,MAX_PATH)){wchar_t* slash=wcsrchr(base,L'\\');if(slash)*slash=0;
            swprintf_s(path,MAX_PATH,L"%s\\configs\\state.ini",base);FILE* state=_wfopen(path,L"r");
            if(state){fgets(profile,sizeof(profile),state);fclose(state);}profile[strcspn(profile,"\r\n")]=0;
            int valid=1;for(char* p=profile;*p;++p){if(*p>='A'&&*p<='Z')*p+=32;if(!isalnum((unsigned char)*p)&&*p!=' '&&*p!='_'&&*p!='-')valid=0;}
            if(valid){swprintf_s(path,MAX_PATH,L"%s\\configs\\%hs%hs",base,profile,profile[0]?".weapon-skins":"weapon-skins.txt");FILE* file=_wfopen(path,L"r");
                if(file){has_file=1;char model[96],skin[128];int lines=0;
                    while(lines++<RR_SKIN_COUNT&&fscanf(file,"%95s %127s",model,skin)==2){int weapon=skin_weapon_model_index(model);if(weapon<0)continue;
                        for(int i=0;i<RR_SKIN_COUNT;++i)if(rr_skin_catalog[i].category==RR_SKIN_WEAPON_CATEGORY&&!strcmp(rr_skin_catalog[i].id,skin)&&skin_weapon_model_index(skin)==weapon){selections[weapon]=i;break;}
                    }fclose(file);
                }
            }
        }
    }
    uint64_t common=rr_u64(rr_u64(character+RR_OFF_CHAR_DATA)+RR_OFF_DATA_COMMON),item=rr_u64(rr_u64(common+RR_OFF_COMMON_ITEM_IN_HANDS)+0x18);char id[96]={0};
    if(!u_is(item,"InventoryItemDescription")||!u_string(rr_u64(item+0x10),id,sizeof(id)))return -1;
    int weapon=skin_weapon_model_index(id);if(weapon<0)return -1;
    return has_file?selections[weapon]:c->skin_select_0;
}
typedef struct {uint64_t dict,array,key,slot,original,applied;int category;} RR_SKIN_VIEW_PATCH;
static struct {uint64_t world,character,references;uint32_t pid;DWORD at;
    uint64_t descriptors[RR_SKIN_COUNT];RR_SKIN_DATA_PATCH fields[RR_SKIN_CATEGORY_COUNT];
    RR_SKIN_VIEW_PATCH views[128];int view_count;RR_SKIN_REVISION revision;RR_SKIN_LOCAL_VIEW local_view;RR_SKIN_WEAPON_LOCAL weapon_view;
} skins;
static SRWLOCK skin_lock=SRWLOCK_INIT;
static volatile LONG skins_stopping;
static int skin_selection(const BR_Config* c,int cat){
    if(cat==RR_SKIN_WEAPON_CATEGORY)return skin_saved_weapon(c,skins.character);
    switch(cat){
#define GET_SKIN(index,field) case index:return c->field;
RR_SKIN_FIELDS(GET_SKIN)
#undef GET_SKIN
default:return -1;}}
static void skin_load_descriptors(void){
    uint64_t sf=rr_al_static(g_module,RR_SF_GAMEMODELS,"GameModels"),refs=rr_u64(sf);
    if(!u_is(refs,"References")||skins.references==refs)return;
    /* Explicit References fields from the supported SDK; runtime class size
       is not stored at U_CLASS_INST_SIZE in this build. */
    static const unsigned offsets[]={0xad8,0x150,0x5e0,0x2f0,0x300,0x370,0x370,0x2e0,0x348,0x310,0x340,0x308,0x2e8,0x360,0x338,0,0x378};
    memset(skins.descriptors,0,sizeof(skins.descriptors));
    for(int f=0;f<RR_SKIN_CATEGORY_COUNT;++f){uint64_t array=0,catalog=offsets[f]?rr_u64(refs+offsets[f]):0;int count=0;
        if(f==15){uint64_t character=rr_u64(rr_u64(rr_u64(g_battle_model+0x90)+0xd0)+0x20),common=rr_u64(rr_u64(character+RR_OFF_CHAR_DATA)+RR_OFF_DATA_COMMON),custom=rr_u64(common+0x110),sex=rr_u64(rr_u64(custom+0x20)+0x18);
            if(u_is(sex,"CharacterSexDescription"))catalog=rr_u64(u_static_fields(u_klass(sex)));}
        if((!u_is(catalog,"Enum`1")&&!u_is(catalog,"ReadOnlyEnum`1"))||!rr_al_list(rr_u64(catalog+0x10),&array,&count,65536)||!count)continue;
        char type[96];if(!u_class_name(u_klass(rr_u64(array+U_ARR_DATA)),type,sizeof(type)))continue;
        int wanted=0;for(int c=0;c<RR_SKIN_CATEGORY_COUNT;++c)if(!strcmp(type,rr_skin_categories[c].type)){wanted=1;break;}
        if(!wanted)continue;
        for(int i=0;i<count;++i){uint64_t item=rr_u64(array+U_ARR_DATA+(uint64_t)i*8);char id[128];
            if(!u_is(item,type)||!u_string(rr_u64(item+0x10),id,sizeof(id)))continue;
            for(int j=0;j<RR_SKIN_COUNT;++j)if(!strcmp(id,rr_skin_catalog[j].id)&&!strcmp(type,rr_skin_categories[rr_skin_catalog[j].category].type))skins.descriptors[j]=item;
        }
    }
    skins.references=refs;
}
static uint64_t skin_descriptor_id(const char* id,int cat){
    for(int i=0;i<RR_SKIN_COUNT;++i)if(rr_skin_catalog[i].category==cat&&!strcmp(id,rr_skin_catalog[i].id))return skins.descriptors[i];return 0;
}
static int skin_weapon_matches(uint64_t common,const char* selected){
    uint64_t item=rr_u64(rr_u64(common+RR_OFF_COMMON_ITEM_IN_HANDS)+0x18);char id[96],a[96]={0},b[96]={0};
    if(!u_is(item,"InventoryItemDescription")||!u_string(rr_u64(item+0x10),id,sizeof(id)))return 0;
    int n=0;for(const char* p=selected;*p&&strncmp(p,"_s_",3)&&n<95;++p)if((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9'))a[n++]=*p;
    n=0;for(const char* p=id;*p&&strncmp(p,"_m",2)&&n<95;++p)if((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9'))b[n++]=*p;
    return a[0]&&!strcmp(a,b);
}
static int skin_bump_customization(uint64_t common){
    uint64_t data=rr_u64(common+0x118);uint32_t version=0;
    if(!u_is(data,"IntData")||!rr_read(data+0x18,&version,4))return 0;
    version=(version+1u)&3u;return rr_write(data+0x18,&version,4);
}
static int skin_publish_customization(uint64_t common,uint64_t custom){
    uint64_t signature=1469598103934665603ULL;
    for(int cat=0;cat<RR_SKIN_CATEGORY_COUNT;++cat)if(rr_skin_categories[cat].group==3){uint64_t value=0,wrapper=rr_u64(custom+rr_skin_categories[cat].offset);if(!u_is(wrapper,"ReferenceData`1")||!rr_read(wrapper+0x18,&value,8))return 0;signature=(signature^value)*1099511628211ULL;}
    uint64_t data=rr_u64(common+0x118);uint32_t current=0;if(!u_is(data,"IntData")||!rr_read(data+0x18,&current,4))return 0;
    uint32_t version=rr_skin_revision_step(&skins.revision,signature,current);
    return current==version||rr_write(data+0x18,&version,4);
}
static void skin_view_restore(int cat){
    for(int i=0;i<skins.view_count;++i){RR_SKIN_VIEW_PATCH* p=&skins.views[i];if(!p->slot||(cat>=0&&p->category!=cat))continue;
        const char* type=rr_skin_categories[p->category].group==1?"CarViewDescription":"HelicopterViewDescription";
        if(u_is(p->dict,"Dictionary`2")&&rr_u64(p->dict+0x18)==p->array&&rr_u64(p->slot-8)==p->key&&
           rr_u64(p->slot)==p->applied&&u_is(p->original,type)){
            if(!rr_write(p->slot,&p->original,8))continue;}
        memset(p,0,sizeof(*p));
    }
    while(skins.view_count>0&&!skins.views[skins.view_count-1].slot)--skins.view_count;
}
static int skin_vehicle_views(uint64_t desc,int cat,int group){
    ENTRY_ROOTS roots;if(!entry_roots(&roots)||roots.world!=g_world||!u_is(roots.updater,"BattleUpdater"))return 0;
    uint64_t content=rr_u64(roots.updater+0xe8),manager=rr_u64(content+(group==1?0x220:0x238));
    const char* vt=group==1?"CarViewDescription":"HelicopterViewDescription";
    if(!u_is(content,"BattleScreenContent")||!u_is(manager,group==1?"CarViewDescriptions":"HelicopterViewDescriptions"))return 0;
    uint64_t dict=rr_u64(manager+0x20),array=rr_u64(dict+0x18),length=0;int count=rr_i32(dict+0x20);
    if(!u_is(dict,"Dictionary`2")||count<1||count>1024||!rr_read(array+0x18,&length,8)||length<(uint64_t)count||length>2048)return 0;
    char target_id[128];if(!u_string(rr_u64(desc+0x10),target_id,sizeof(target_id)))return 0;
    uint64_t target=0;
    for(int i=0;i<count;++i){uint64_t at=array+0x20+(uint64_t)i*24;char key[128];
        if(rr_i32(at+4)<-1||!u_string(rr_u64(at+8),key,sizeof(key))||strcmp(key,target_id))continue;target=rr_u64(at+16);break;}
    if(!u_is(target,vt))return 0;
    uint64_t family=loot_delegate_value(rr_u64(desc+(group==1?0x58:0x60)),0,NULL);if(!PL(family))return 0;
    /* Validation only. Shared catalog entries must never stay overridden. */
    return 1;
}
static int skin_vehicle_owned(uint64_t model,int group){
    if(group!=1&&group!=2)return 0;
    int64_t local_public_id=0;
    if(g_cs_ready)EnterCriticalSection(&g_cache_cs);
    for(int i=0;i<g_ncache;++i)if(g_cache[i].local==RR_LOCAL_CONFIRMED){local_public_id=g_cache[i].public_id;break;}
    if(g_cs_ready)LeaveCriticalSection(&g_cache_cs);
    uint64_t owner=rr_u64(model+(group==1?0x30:0xD8)),data=u_is(owner,"VehicleOwnerModel")?rr_u64(owner+0x10):0;
    return local_public_id>0&&rr_social_public_id_data(data)&&(int64_t)rr_u64(data+0x18)==local_public_id;
}
static int skin_has_matching_vehicle(uint64_t desc,int group){
    uint64_t family=loot_delegate_value(rr_u64(desc+(group==1?0x58:0x60)),0,NULL);
    uint64_t dictionary=rr_u64(g_battle+0x50),entries=rr_u64(dictionary+0x18);int used=rr_i32(dictionary+0x20);
    if(!PL(family)||!u_is(g_battle,"BattleEntitiesModel")||!u_is(dictionary,"Dictionary`2")||used<0||used>8192)return 0;
    for(int i=0;i<used;++i){uint64_t row=entries+0x20+(uint64_t)i*24,entity=rr_u64(row+16);
        if(rr_i32(row+4)<-1||!u_is(entity,group==1?"CarEntityModel":"HelicopterEntityModel"))continue;
        uint64_t model=rr_u64(entity+0x18);if(!u_is(model,group==1?"CarModel":"HelicopterModel"))continue;
        uint64_t source=rr_u64(model+(group==1?0x78:0x48));if(!u_is(source,group==1?"CarDescription":"HelicopterDescription"))continue;
        if(loot_delegate_value(rr_u64(source+(group==1?0x58:0x60)),0,NULL)==family)return 1;
    }
    return 0;
}
static int skin_refresh_active_vehicles(uint64_t selected,int group){
    ENTRY_ROOTS roots;if(!entry_roots(&roots)||roots.world!=g_world)return 1;
    uint64_t owner=rr_u64(roots.updater+0x90),models=rr_u64(g_battle+0x50),entries=rr_u64(models+0x18),updates=rr_u64(owner+0x38),array=rr_u64(updates+0x18);int used=rr_i32(models+0x20),ucount=rr_i32(updates+0x20);
    if(!u_is(owner,"BattleEntitiesUpdater")||!u_is(models,"Dictionary`2")||!u_is(updates,"Dictionary`2")||used<0||used>8192||ucount<0||ucount>8192)return 1;
    uint64_t content=rr_u64(roots.updater+0xe8),manager=rr_u64(content+(group==1?0x220:0x238)),views=rr_u64(manager+0x20),view_entries=rr_u64(views+0x18);int vcount=rr_i32(views+0x20);
    if(!u_is(views,"Dictionary`2")||vcount<0||vcount>1024)return 1;
    uint64_t family=selected?loot_delegate_value(rr_u64(selected+(group==1?0x58:0x60)),0,NULL):0;
    uint64_t common=rr_u64(rr_u64(skins.character+RR_OFF_CHAR_DATA)+RR_OFF_DATA_COMMON),occupied_data=rr_u64(common+0xF0);int occupied=0,matched=0;
    if(!PL(occupied_data)||!rr_read(occupied_data+0x18,&occupied,4))return 1;
    for(int i=0;i<used;++i){uint64_t row=entries+0x20+(uint64_t)i*24,entity=rr_u64(row+16);if(rr_i32(row+4)<-1||!u_is(entity,group==1?"CarEntityModel":"HelicopterEntityModel"))continue;
        uint64_t model=rr_u64(entity+0x18),source=rr_u64(model+(group==1?0x78:0x48));if(!u_is(source,group==1?"CarDescription":"HelicopterDescription"))continue;
        int customize=selected&&skin_vehicle_owned(model,group)&&loot_delegate_value(rr_u64(source+(group==1?0x58:0x60)),0,NULL)==family;
        int id=rr_i32(row+8);uint64_t updater=0;for(int j=0;j<ucount;++j){uint64_t at=array+0x20+(uint64_t)j*24;if(rr_i32(at+4)>=-1&&rr_i32(at+8)==id){updater=rr_u64(at+16);break;}}
        if(!u_is(updater,group==1?"CarEntitySkinViewUpdater":"HelicopterEntitySkinViewUpdater"))continue;
        uint64_t desired=0,source_slot=0,original_view=0;char source_id[128],selected_id[128];if(!u_string(rr_u64(source+0x10),source_id,sizeof(source_id)))continue;
        if(customize&&!u_string(rr_u64(selected+0x10),selected_id,sizeof(selected_id)))continue;
        for(int j=0;j<vcount;++j){uint64_t at=view_entries+0x20+(uint64_t)j*24;char key[128];if(rr_i32(at+4)>=-1&&u_string(rr_u64(at+8),key,sizeof(key))&&!strcmp(key,source_id)){desired=rr_u64(at+16);break;}}
        original_view=desired;
        for(int j=0;j<vcount;++j){uint64_t at=view_entries+0x20+(uint64_t)j*24;char key[128];
            if(rr_i32(at+4)<-1||!u_string(rr_u64(at+8),key,sizeof(key)))continue;
            if(!strcmp(key,source_id))source_slot=at+16;
            if(customize&&!strcmp(key,selected_id))desired=rr_u64(at+16);
        }
        if(!source_slot||!u_is(desired,group==1?"CarViewDescription":"HelicopterViewDescription"))continue;if(!selected||customize)++matched;
        uint64_t scope_model=customize?rr_u64(updater+(group==1?0x68:0x78)):0;
        /* Repair holds after a tool restart too, including an occupied car;
           preparation never removes or rebuilds the current entity. */
        if(customize&&!vehicle_content_requested(scope_model,original_view))
            return vehicle_refresh_scoped(owner,row+16,entity,id,source_slot,original_view,desired,scope_model,1,occupied_data+0x18)?7:5;
        if(rr_u64(updater+(group==1?0x58:0x60))==desired)continue;
        if(occupied==id)return 8;
        return vehicle_refresh_scoped(owner,row+16,entity,id,customize?source_slot:0,original_view,desired,scope_model,0,occupied_data+0x18)?7:5;
    }
    return matched?2:6;
}
static void skin_restore_fields(uint64_t common){
    int changed=0;for(int i=0;i<RR_SKIN_CATEGORY_COUNT;++i)if(skins.fields[i].active){
        if(rr_skin_data_restore(&skins.fields[i])&&rr_skin_categories[i].group==3)changed=1;}
    if(changed&&u_is(common,"BattleCharacterCommonData"))skin_bump_customization(common);
}
static void skins_tick_locked(int stop){
    BR_Config* c=br_get();uint64_t entities=rr_u64(g_battle_model+0x90),player=rr_u64(entities+0xd0),character=rr_u64(player+0x20);
    if(stop||!c->skin_enabled){skin_restore_fields(skins.local_view.common);skin_weapon_local_restore(&skins.weapon_view);skin_local_view_restore(&skins.local_view);skin_view_restore(-1);if(stop)vehicle_refresh_restore();else {skin_refresh_active_vehicles(0,1);skin_refresh_active_vehicles(0,2);}memset(c->telem_skin,0,sizeof(c->telem_skin));return;}
    if(!u_is(player,"PlayerEntityModel")||!u_is(character,"BattleCharacterModel")){for(int i=0;i<RR_SKIN_CATEGORY_COUNT;++i)c->telem_skin[i]=c->skin_enabled?1:0;return;}
    uint64_t data=rr_u64(character+RR_OFF_CHAR_DATA),common=rr_u64(data+RR_OFF_DATA_COMMON),custom=rr_u64(common+0x110);
    if(!u_is(common,"BattleCharacterCommonData")||!u_is(custom,"CustomizationData"))return;
    if(skins.pid!=g_rr_pid||skins.world!=g_world||skins.character!=character){
        if(skins.pid==g_rr_pid){skin_restore_fields(skins.local_view.common);skin_weapon_local_restore(&skins.weapon_view);skin_local_view_restore(&skins.local_view);skin_view_restore(-1);vehicle_refresh_restore();}
        memset(&skins,0,sizeof(skins));skins.pid=g_rr_pid;skins.world=g_world;skins.character=character;
    }
    skin_load_descriptors();
    uint64_t protected_slots=0;int needs_customization=0;for(int cat=0;cat<RR_SKIN_CATEGORY_COUNT;++cat)if(rr_skin_categories[cat].group==3&&skin_selection(c,cat)>=0){needs_customization=1;protected_slots|=1ULL<<((rr_skin_categories[cat].offset-0x20)/8);}
    int local_ready=needs_customization&&skin_local_view_prepare(&skins.local_view,character,common,custom)&&skin_local_view_sync(&skins.local_view,custom,protected_slots);
    int customization_active=0,customization_changed=0;
    for(int cat=0;cat<RR_SKIN_CATEGORY_COUNT;++cat){int index=skin_selection(c,cat),group=rr_skin_categories[cat].group;RR_SKIN_DATA_PATCH* patch=&skins.fields[cat];
        if(index<0){if(patch->active&&rr_skin_data_restore(patch)&&group==3)customization_changed=1;if(group==0)skin_weapon_local_restore(&skins.weapon_view);if(group==1||group==2){skin_view_restore(cat);int state=skin_refresh_active_vehicles(0,group);c->telem_skin[cat]=(state==7||state==8||state==5)?state:0;}else c->telem_skin[cat]=0;continue;}
        if(index>=RR_SKIN_COUNT||rr_skin_catalog[index].category!=cat){c->telem_skin[cat]=5;continue;}
        uint64_t target=skins.descriptors[index];if(!u_is(target,rr_skin_categories[cat].type)){c->telem_skin[cat]=1;continue;}
        if(group==3&&!local_ready){c->telem_skin[cat]=5;continue;}
        if(group==1||group==2){if(patch->applied!=target){skin_view_restore(cat);patch->applied=target;}c->telem_skin[cat]=skin_vehicle_views(target,cat,group)?skin_refresh_active_vehicles(target,group):1;continue;}
        if(group==0&&!skin_weapon_matches(common,rr_skin_catalog[index].id)){rr_skin_data_restore(patch);skin_weapon_local_restore(&skins.weapon_view);c->telem_skin[cat]=4;continue;}
        if(group==0&&!skin_weapon_local_prepare(&skins.weapon_view,character,common,target)){c->telem_skin[cat]=5;continue;}
        uint64_t owner=group==0?skins.weapon_view.common:skins.local_view.custom,slot=owner+(group==0?0x1d0:rr_skin_categories[cat].offset);
        int okay=rr_skin_data_apply(patch,owner,slot,target,rr_skin_categories[cat].type);
        if(okay&&group==3)customization_active=1;c->telem_skin[cat]=okay?2:5;
    }
    if(customization_active||customization_changed){if(!skin_publish_customization(skins.local_view.common,skins.local_view.custom))for(int cat=0;cat<RR_SKIN_CATEGORY_COUNT;++cat)if(rr_skin_categories[cat].group==3&&skins.fields[cat].active)c->telem_skin[cat]=5;}
    if(!needs_customization)skin_local_view_restore(&skins.local_view);
}
void game_skins_tick(void){if(InterlockedCompareExchange(&skins_stopping,0,0))return;AcquireSRWLockExclusive(&skin_lock);DWORD now=GetTickCount();if(!InterlockedCompareExchange(&skins_stopping,0,0)&&now-skins.at>=125){skins.at=now;skins_tick_locked(0);}ReleaseSRWLockExclusive(&skin_lock);}
void game_skins_shutdown(void){InterlockedExchange(&skins_stopping,1);AcquireSRWLockExclusive(&skin_lock);skins_tick_locked(1);ReleaseSRWLockExclusive(&skin_lock);}
int game_skins_debug_text(char* output,unsigned capacity){
    AcquireSRWLockShared(&skin_lock);unsigned cars=0,loaded=0;
    for(unsigned i=0;i<vehicle_content_count;++i){uint64_t source=vehicle_content_holds[i].source;
        if(u_is(source,"CarViewDescription")){++cars;uint64_t content=rr_u64(source+0x30);unsigned char ready=0;
            if(PL(content)&&rr_read(content+0x1B,&ready,1)&&ready==1)++loaded;}}
    int count=snprintf(output,capacity,"vehicle_content holds=%u car_scopes=%u loaded_exhaust=%u pending=%u done=%u",
        vehicle_content_count,cars,loaded,vehicle_refresh.remote?rr_u32(vehicle_refresh.remote+64):0,vehicle_refresh.remote?rr_u32(vehicle_refresh.remote+68):0);
    ReleaseSRWLockShared(&skin_lock);return count;
}
