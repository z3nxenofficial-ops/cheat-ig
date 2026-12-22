/* Locate the local character's presentation loader; never traverse gameplay
   models or arbitrary graphs. The tree is bounded and type checked. */
static uint64_t skin_find_loader_tree(uint64_t object,int depth,int* budget){
    if(depth>14||--*budget<0)return 0;
    char type[96]={0};if(!u_class_name(u_klass(object),type,sizeof(type)))return 0;
    if(!strcmp(type,"CachedCharacterCustomizationLoadingModelUpdater")||!strcmp(type,"CharacterCustomizationLoadingModelUpdater"))return object;
    if(!strcmp(type,"CompositeUpdater")){
        uint64_t array=0;int count=0;if(!rr_al_list(rr_u64(object+0x10),&array,&count,256))return 0;
        for(int i=0;i<count;++i){uint64_t found=skin_find_loader_tree(rr_u64(array+0x20+(uint64_t)i*8),depth+1,budget);if(found)return found;}
    }else if(!strcmp(type,"PlayerSexEntityViewUpdater"))return skin_find_loader_tree(rr_u64(object+0xf0),depth+1,budget);
    else if(!strcmp(type,"PlayerEntityViewUpdater"))return skin_find_loader_tree(rr_u64(object+0x18),depth+1,budget);
    else if(!strcmp(type,"CommonBattleCharacterEntityViewUpdater"))return skin_find_loader_tree(rr_u64(object+0x10),depth+1,budget);
    else if(!strcmp(type,"CharacterCustomizationViewUpdater"))return skin_find_loader_tree(rr_u64(object+0x10),depth+1,budget);
    return 0;
}
static uint64_t skin_find_local_loader(uint64_t character){
    ENTRY_ROOTS roots;if(!entry_roots(&roots)||roots.world!=g_world)return 0;
    uint64_t updater=rr_u64(roots.updater+0x90),dict=rr_u64(updater+0x38),entries=rr_u64(dict+0x18);int count=rr_i32(dict+0x20),id=rr_i32(character+RR_OFF_CHAR_ID);
    if(!u_is(updater,"BattleEntitiesUpdater")||!u_is(dict,"Dictionary`2")||count<0||count>4096)return 0;
    for(int i=0;i<count;++i){uint64_t row=entries+0x20+(uint64_t)i*24;if(rr_i32(row+4)<-1||rr_i32(row+8)!=id)continue;int budget=1024;return skin_find_loader_tree(rr_u64(row+16),0,&budget);}
    return 0;
}
typedef struct {uint64_t loader,memory,common,custom,original_model,original_version;} RR_SKIN_LOCAL_VIEW;
static int skin_local_view_restore(RR_SKIN_LOCAL_VIEW* p){
    if(!p->memory)return 1;
    if(rr_u64(p->loader+0x18)==p->memory+0x680&&!rr_write(p->loader+0x18,&p->original_model,8))return 0;
    if(rr_u64(p->loader+0x20)==p->memory+0x700&&!rr_write(p->loader+0x20,&p->original_version,8))return 0;
    /* Native read-only backing stays allocated until the game exits. A game
       frame or async loader can still be reading it after detachment. */
    memset(p,0,sizeof(*p));return 1;
}
static int skin_local_view_prepare(RR_SKIN_LOCAL_VIEW* p,uint64_t character,uint64_t common,uint64_t custom){
    uint64_t loader=skin_find_local_loader(character);
    if(!loader)return 0;
    if(p->loader==loader&&rr_u64(loader+0x18)==p->memory+0x680&&rr_u64(loader+0x20)==p->memory+0x700)return 1;
    if(!skin_local_view_restore(p))return 0;
    uint64_t model=rr_u64(loader+0x18),version_model=rr_u64(loader+0x20),version_data=rr_u64(version_model+0x10);
    if(!u_is(model,"CustomizationModel")||!u_is(version_model,"CustomizationVersionModel")||!u_is(version_data,"IntData")||rr_u64(model+0x10)!=custom)return 0;
    unsigned char image[0x2000]={0};
    if(!rr_read(common,image,0x200)||!rr_read(custom,image+0x400,0x140)||!rr_read(version_data,image+0x600,0x40)||!rr_read(model,image+0x680,0x18)||!rr_read(version_model,image+0x700,0x18))return 0;
    for(unsigned off=0x20;off<=0x138;off+=8){uint64_t wrapper=0;memcpy(&wrapper,image+0x400+off,8);if(!PL(wrapper)||!rr_read(wrapper,image+0x800+(off-0x20)*8,0x40))return 0;}
    uint64_t memory=0;if(!rr_drv_alloc_remote(g_rr_pid,sizeof(image),PAGE_READWRITE,&memory))return 0;
    uint64_t pointer=memory+0x400;memcpy(image+0x110,&pointer,8);memcpy(image+0x690,&pointer,8);
    pointer=memory+0x600;memcpy(image+0x118,&pointer,8);memcpy(image+0x710,&pointer,8);
    for(unsigned off=0x20;off<=0x138;off+=8){pointer=memory+0x800+(off-0x20)*8;memcpy(image+0x400+off,&pointer,8);}
    if(!rr_write(memory,image,sizeof(image)))return 0;
    *p=(RR_SKIN_LOCAL_VIEW){loader,memory,memory,memory+0x400,model,version_model};
    pointer=memory+0x680;if(!rr_write(loader+0x18,&pointer,8)){skin_local_view_restore(p);return 0;}
    pointer=memory+0x700;if(!rr_write(loader+0x20,&pointer,8)){skin_local_view_restore(p);return 0;}
    return rr_u64(loader+0x18)==memory+0x680&&rr_u64(loader+0x20)==memory+0x700;
}
static int skin_local_view_sync(const RR_SKIN_LOCAL_VIEW* p,uint64_t custom,uint64_t protected_slots){
    for(unsigned off=0x20;off<=0x138;off+=8){if(protected_slots&(1ULL<<((off-0x20)/8)))continue;uint64_t original=rr_u64(custom+off),copy=rr_u64(p->custom+off),value=0;
        if(u_klass(original)!=u_klass(copy)||!rr_read(original+0x18,&value,8))return 0;
        if(rr_u64(copy+0x18)!=value&&!rr_write(copy+0x18,&value,8))return 0;
    }
    return 1;
}
