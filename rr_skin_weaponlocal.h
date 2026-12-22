/* Only the cosmetic PrimitiveModel backing is redirected. Replicated skin,
   item selection, weapon stats and character animation data remain original. */
typedef struct {uint64_t primitive,primitive_class,original,memory,common;} RR_SKIN_WEAPON_LOCAL;
static int skin_weapon_local_restore(RR_SKIN_WEAPON_LOCAL* p){
    if(!p->memory)return 1;
    if(u_klass(p->primitive)==p->primitive_class&&rr_u64(p->primitive+0x10)==p->memory+0x400){
        if(!u_is(p->original,"ReferenceData`1")||!rr_write(p->primitive+0x10,&p->original,8)||rr_u64(p->primitive+0x10)!=p->original)return 0;
    }
    /* Retain backing until game exit for any in-flight cosmetic reads. */
    memset(p,0,sizeof(*p));return 1;
}
static int skin_weapon_local_prepare(RR_SKIN_WEAPON_LOCAL* p,uint64_t character,uint64_t common,uint64_t target){
    uint64_t primitive=rr_u64(character+0x308);
    if(!u_is(character,"BattleCharacterModel")||!u_is(common,"BattleCharacterCommonData")||!u_is(primitive,"PrimitiveModel`1")||!u_is(target,"WeaponSkinDescription"))return 0;
    if(p->primitive==primitive&&p->memory&&u_klass(primitive)==p->primitive_class&&rr_u64(primitive+0x10)==p->memory+0x400)return 1;
    if(!skin_weapon_local_restore(p))return 0;
    uint64_t original=rr_u64(primitive+0x10);if(!u_is(original,"ReferenceData`1")||rr_u64(common+0x1d0)!=original)return 0;
    unsigned char image[0x1000]={0};if(!rr_read(common,image,0x200)||!rr_read(original,image+0x400,0x40))return 0;
    uint64_t memory=0;if(!rr_drv_alloc_remote(g_rr_pid,sizeof(image),PAGE_READWRITE,&memory))return 0;
    uint64_t backing=memory+0x400;memcpy(image+0x1d0,&backing,8);memcpy(image+0x418,&target,8);if(!rr_write(memory,image,sizeof(image)))return 0;
    *p=(RR_SKIN_WEAPON_LOCAL){primitive,u_klass(primitive),original,memory,memory};
    if(!rr_write(primitive+0x10,&backing,8)||rr_u64(primitive+0x10)!=backing){skin_weapon_local_restore(p);return 0;}
    return 1;
}
