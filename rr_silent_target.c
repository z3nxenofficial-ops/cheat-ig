#include "rr_silent_target.h"
#include "rr_hitbox.h"
#include "rr_hitgroups.h"
#include "menu_bridge.h"
#include <math.h>
#include <string.h>

enum { RR_ST_MAX_AGE_MS=50, RR_ST_MAX_LEAD_MS=35 };

void rr_st_reset(RR_ST_STATE* state){if(state){memset(state,0,sizeof(*state));state->area=-1;}}
static unsigned sample_at(const RR_PLAYER* p,unsigned fallback){
    return p->pose_sample_at?p->pose_sample_at:fallback;
}
static int finite3(RR_V3 v){return isfinite(v.x)&&isfinite(v.y)&&isfinite(v.z);}
static float length2(RR_V3 v){return v.x*v.x+v.y*v.y+v.z*v.z;}
static RR_V3 sub(RR_V3 a,RR_V3 b){return (RR_V3){a.x-b.x,a.y-b.y,a.z-b.z};}
static RR_ST_TRACK* find_track(RR_ST_STATE* state,const RR_PLAYER* p){
    for(int i=0;i<RR_MAX_PLAYERS;++i)
        if(state->track[i].addr==p->addr&&state->track[i].id==p->id)return state->track+i;
    return NULL;
}
void rr_st_observe(RR_ST_STATE* state,uint64_t world,const RR_PLAYER* players,int count,
                   unsigned snapshot_at,unsigned now){
    if(!state)return;
    if(state->world!=world){rr_st_reset(state);state->world=world;}
    if(!world||!players||count<0||count>RR_MAX_PLAYERS){rr_st_reset(state);return;}
    for(int i=0;i<count;++i){
        const RR_PLAYER* p=players+i;
        if(!p->addr||!p->valid||p->local||p->is_vehicle||p->is_loot||!finite3(p->pos))continue;
        unsigned at=sample_at(p,snapshot_at);
        RR_ST_TRACK* t=find_track(state,p);
        int observed=t!=NULL;
        if(now-at>RR_ST_MAX_AGE_MS){if(t){t->moving=0;t->steady=0;}continue;}
        if(!t){
            for(int j=0;j<RR_MAX_PLAYERS;++j)
                if(!state->track[j].addr||now-state->track[j].at>250){t=state->track+j;break;}
            if(!t)continue;
            memset(t,0,sizeof(*t));t->addr=p->addr;t->id=p->id;
        }
        unsigned dt=at-t->at;
        int same=observed&&t->rig==p->cham_rig&&t->crouch==p->crouch&&t->inveh==p->inveh&&t->full_rig==p->full_rig;
        if(same&&dt==0)continue;
        if(same&&dt<4)continue;
        RR_V3 delta=sub(p->pos,t->position);
        float speed2=dt?length2(delta)*1000000.0f/((float)dt*dt):INFINITY;
        float limit=p->inveh?60.0f:14.0f;
        int moving=same&&dt>=4&&dt<=100&&isfinite(speed2)&&speed2>=.04f&&speed2<=limit*limit;
        RR_V3 velocity=moving?(RR_V3){delta.x*1000/dt,delta.y*1000/dt,delta.z*1000/dt}:(RR_V3){0};
        float old_speed2=length2(t->velocity);
        float dot=velocity.x*t->velocity.x+velocity.y*t->velocity.y+velocity.z*t->velocity.z;
        int consistent=t->moving&&moving&&dot>0&&dot*dot>=.64f*speed2*old_speed2&&
                       speed2>=old_speed2*.25f&&speed2<=old_speed2*4.0f;
        t->steady=moving?(consistent?(t->steady<3?t->steady+1:3):1):0;
        t->moving=moving;t->velocity=velocity;
        t->position=p->pos;t->at=at;t->rig=p->cham_rig;t->crouch=p->crouch;
        t->inveh=p->inveh;t->full_rig=p->full_rig;
    }
}

static int joint(const RR_PLAYER* p,int bone,RR_V3* out){
    if(bone<0||bone>=p->nbones||bone>=RR_MAX_BONES)return 0;
    RR_V3 v={p->bone[bone][0],p->bone[bone][1],p->bone[bone][2]};
    if(!finite3(v)||length2(sub(v,p->pos))>36.0f)return 0;
    *out=v;return 1;
}
static int middle(const RR_PLAYER* p,int a,int b,RR_V3* out){
    RR_V3 x,y;
    if(!joint(p,a,&x)||!joint(p,b,&y))return 0;
    *out=(RR_V3){(x.x+y.x)*.5f,(x.y+y.y)*.5f,(x.z+y.z)*.5f};return 1;
}
/* Sample the interior of the chosen area. Facial animation joints, fingertips
 * and the head's top marker are poor defaults for the centre of a hit region. */
int rr_aim_region_point(const RR_PLAYER* p,int group,int side,RR_V3* out){
    if(!p||!out)return 0;
    if(!p->mesh_bones||p->nbones<1||p->nbones>RR_MAX_BONES)return 0;
    if(!p->full_rig){
        if(group<0||group>RR_AIM_PELVIS)return 0;
        if(group==RR_AIM_HEAD&&p->nbones==7&&p->bone_group[0]==5)
            return middle(p,5,6,out);
        return joint(p,p->bone_group[group],out);
    }
    if(p->nbones!=RR_CHAM_BONES)return 0;
    switch(group){
    case RR_AIM_HEAD:{
        RR_V3 a,b;
        if(!joint(p,RR_RIG_M_HEAD_1_JNT,&a)||!joint(p,RR_RIG_M_HEAD_2_JNT,&b))return 0;
        float span=length2(sub(a,b));
        if(span<.0025f||span>.25f)return 0;
        return middle(p,RR_RIG_M_HEAD_1_JNT,RR_RIG_M_HEAD_2_JNT,out);
    }
    case RR_AIM_NECK:return joint(p,RR_RIG_M_NECK_JNT,out);
    case RR_AIM_CHEST:return middle(p,RR_RIG_M_SPINE_2_JNT,RR_RIG_M_SPINE_3_JNT,out);
    case RR_AIM_PELVIS:return joint(p,RR_RIG_M_SPINE_1_JNT,out);
    case RR_AIM_FACE:return middle(p,RR_RIG_L_HEAD01_EYE_JNT,RR_RIG_R_HEAD01_EYE_JNT,out);
    case RR_AIM_ARMS:return middle(p,side?RR_RIG_R_ARM_1_JNT:RR_RIG_L_ARM_1_JNT,
                                   side?RR_RIG_R_ARM_2_JNT:RR_RIG_L_ARM_2_JNT,out);
    case RR_AIM_LEGS:return middle(p,side?RR_RIG_R_LEG_1_JNT:RR_RIG_L_LEG_1_JNT,
                                   side?RR_RIG_R_LEG_2_JNT:RR_RIG_L_LEG_2_JNT,out);
    case RR_AIM_HANDS:return joint(p,side?RR_RIG_R_ARM_3_JNT:RR_RIG_L_ARM_3_JNT,out);
    case RR_AIM_FEET:return middle(p,side?RR_RIG_R_FOOT_1_JNT:RR_RIG_L_FOOT_1_JNT,
                                   side?RR_RIG_R_FOOT_2_JNT:RR_RIG_L_FOOT_2_JNT,out);
    default:return 0;
    }
}
RR_V3 rr_st_age_correct(RR_ST_STATE* state,const RR_PLAYER* p,RR_V3 point,int group,
                         unsigned snapshot_at,unsigned now){
    if(!state)return point;
    RR_ST_TRACK* t=find_track(state,p);
    unsigned at=sample_at(p,snapshot_at),age=now-at;
    if(!t||!t->moving||t->steady<2||t->at!=at||t->rig!=p->cham_rig||age>RR_ST_MAX_AGE_MS)return point;
    /* This compensates measured sample age only. Mouse smoothing, ping and
     * unknown projectile speed must not add arbitrary extra lead. */
    float seconds=(float)(age>RR_ST_MAX_LEAD_MS?RR_ST_MAX_LEAD_MS:age)*.001f;
    float speed=sqrtf(length2(t->velocity));
    float cap=(group==RR_AIM_HEAD||group==RR_AIM_FACE)? .20f:.35f;
    if(speed*seconds>cap)seconds=cap/speed;
    return (RR_V3){point.x+t->velocity.x*seconds,point.y+t->velocity.y*seconds,point.z+t->velocity.z*seconds};
}
static int segment(const RR_PLAYER* p,int a,int b,float fraction,RR_V3* out){
    RR_V3 x,y;
    if(!joint(p,a,&x)||!joint(p,b,&y)||length2(sub(x,y))>1.44f)return 0;
    *out=(RR_V3){x.x+(y.x-x.x)*fraction,x.y+(y.y-x.y)*fraction,x.z+(y.z-x.z)*fraction};return 1;
}
/* First try region centres; then interior points on measured body segments.
 * This covers a partially exposed torso or forearm without selecting a
 * tongue, eyebrow, weapon helper or an estimated standing-height marker. */
static int area_point(const RR_PLAYER* p,int area,int side,int quality,int variant,RR_V3* out){
    if(!quality)return variant==0&&rr_aim_region_point(p,area,side,out);
    if(!p->mesh_bones||!p->full_rig||p->nbones!=RR_CHAM_BONES)return 0;
    float fraction=variant?.75f:.25f;
    switch(area){
    case RR_AIM_CHEST:return segment(p,RR_RIG_M_SPINE_2_JNT,RR_RIG_M_SPINE_3_JNT,fraction,out);
    case RR_AIM_ARMS:return !variant&&segment(p,side?RR_RIG_R_ARM_2_JNT:RR_RIG_L_ARM_2_JNT,
                                               side?RR_RIG_R_ARM_3_JNT:RR_RIG_L_ARM_3_JNT,.5f,out);
    case RR_AIM_LEGS:return !variant&&segment(p,side?RR_RIG_R_LEG_2_JNT:RR_RIG_L_LEG_2_JNT,
                                               side?RR_RIG_R_LEG_3_JNT:RR_RIG_L_LEG_3_JNT,.5f,out);
    default:return 0;
    }
}
static int area_pick(RR_ST_STATE* state,const RR_PLAYER* p,int area,const RR_CAMERA* cam,
                       int width,int height,float radius,const BR_Config* config,
                       unsigned snapshot_at,unsigned now,int (*clear)(RR_V3,RR_V3),RR_AIM_PICK* out){
    if(config->aa_multipoint){
        RR_HITBOX boxes[RR_HITBOX_MAX];int count=rr_hitbox_build(p,boxes),found=0;
        float best=radius*radius;
        for(int i=0;i<count;++i){
            if(boxes[i].group!=area)continue;
            RR_V3 points[RR_HITBOX_SAMPLES];int samples=rr_hitbox_samples(boxes+i,points);
            for(int j=0;j<samples;++j){
                RR_V3 measured=points[j],point=rr_st_age_correct(state,p,measured,area,snapshot_at,now);
                float range2=length2(sub(point,cam->pos)),sx,sy;
                if(!isfinite(range2)||(config->aa_dist>0&&range2>(float)config->aa_dist*config->aa_dist)||
                   !game_w2s(cam,&point,width,height,&sx,&sy)||!isfinite(sx)||!isfinite(sy)||
                   sx<0||sy<0||sx>=width||sy>=height)continue;
                float dx=sx-width*.5f,dy=sy-height*.5f,score=dx*dx+dy*dy;
                if(!isfinite(score)||score>best||(found&&score==best))continue;
                if(clear&&(clear(cam->pos,measured)!=1||
                   (length2(sub(point,measured))>1e-8f&&clear(cam->pos,point)!=1)))continue;
                *out=(RR_AIM_PICK){p,point,dx,dy};best=score;found=1;
            }
        }
        return found;
    }
    int sides=(area==RR_AIM_ARMS||area==RR_AIM_LEGS||area==RR_AIM_HANDS||area==RR_AIM_FEET)?2:1;
    for(int quality=0;quality<2;++quality){
        int found=0;float best=INFINITY;
        for(int side=0;side<sides;++side){
            for(int variant=0;variant<(quality?2:1);++variant){
                RR_V3 measured;float sx,sy;
                if(!area_point(p,area,side,quality,variant,&measured))continue;
                RR_V3 point=rr_st_age_correct(state,p,measured,area,snapshot_at,now);
                float range2=length2(sub(point,cam->pos));
                if(!isfinite(range2)||(config->aa_dist>0&&range2>(float)config->aa_dist*config->aa_dist)||
                   !game_w2s(cam,&point,width,height,&sx,&sy)||!isfinite(sx)||!isfinite(sy)||
                   sx<0||sy<0||sx>width||sy>height)continue;
                float dx=sx-width*.5f,dy=sy-height*.5f,score=dx*dx+dy*dy;
                if(!isfinite(score)||score>radius*radius||score>=best)continue;
                /* A predicted point outside cover does not make a currently
                 * occluded bone visible. Both rays must be confirmed clear. */
                if(clear&&(clear(cam->pos,measured)!=1||
                   (length2(sub(point,measured))>1e-8f&&clear(cam->pos,point)!=1)))continue;
                *out=(RR_AIM_PICK){p,point,dx,dy};best=score;found=1;
            }
        }
        if(found)return 1;
    }
    return 0;
}
static int configured_pick(RR_ST_STATE* state,const RR_PLAYER* p,const RR_CAMERA* cam,
                            int width,int height,float radius,const BR_Config* config,
                            unsigned snapshot_at,unsigned now,int (*clear)(RR_V3,RR_V3),RR_AIM_PICK* out,int* area_out){
    unsigned mask=rr_hg_mask(config),available=0;int areas[RR_HG_COUNT]={0};
    RR_AIM_PICK candidates[RR_HG_COUNT]={0};float best[RR_HG_COUNT];
    for(int i=0;i<RR_HG_COUNT;++i)best[i]=INFINITY;
    for(int area=0;area<RR_AIM_AUTO;++area){
        if(config->aa_multipoint&&area==RR_AIM_FACE)continue; /* Head volume already covers the face. */
        int category=rr_hg_category(area);RR_AIM_PICK candidate;
        if(category<0||!(mask&(1u<<category))||
           !area_pick(state,p,area,cam,width,height,radius,config,snapshot_at,now,clear,&candidate))continue;
        float score=candidate.dx*candidate.dx+candidate.dy*candidate.dy;
        if(score<best[category]){candidates[category]=candidate;areas[category]=area;best[category]=score;available|=1u<<category;}
    }
    if(!available)return 0;
    int weights[RR_HG_COUNT];rr_hg_weights(config,weights);
    int selected=rr_hg_count(mask)>1?rr_hg_choose(available,weights,config->aim_sample):-1;
    if(rr_hg_count(mask)>1&&selected<0){int total=0;for(int i=0;i<RR_HG_COUNT;++i)if(mask&(1u<<i))total+=weights[i];if(total)return 0;}
    if(selected<0){float score=INFINITY;for(int i=0;i<RR_HG_COUNT;++i)if((available&(1u<<i))&&best[i]<score){selected=i;score=best[i];}}
    *out=candidates[selected];*area_out=areas[selected];return 1;
}
int rr_aim_configured_point(const RR_PLAYER* p,const RR_CAMERA* cam,int width,int height,
                            float radius,const BR_Config* config,RR_V3* out,int (*clear)(RR_V3,RR_V3)){
    if(!p||!cam||!cam->valid||!config||!out||width<1||height<1||!(radius>0))return 0;
    RR_AIM_PICK candidate;int area;
    if(!configured_pick(NULL,p,cam,width,height,radius,config,0,0,clear,&candidate,&area))return 0;
    *out=candidate.point;return 1;
}
static int point_pick(RR_ST_STATE* state,const RR_PLAYER* p,int group,const RR_CAMERA* cam,
                       int width,int height,float radius,const BR_Config* config,
                       unsigned snapshot_at,unsigned now,int (*clear)(RR_V3,RR_V3),RR_AIM_PICK* out,int* area_out){
    if(config->aa_regions)return configured_pick(state,p,cam,width,height,radius,config,snapshot_at,now,clear,out,area_out);
    if(group==RR_AIM_AUTO)group=RR_AIM_CLOSEST;
    if(group!=RR_AIM_CLOSEST&&area_pick(state,p,group,cam,width,height,radius,config,snapshot_at,now,clear,out)){
        *area_out=group;return 1;
    }
    static const int fallback[]={RR_AIM_CHEST,RR_AIM_PELVIS,RR_AIM_NECK,RR_AIM_ARMS,RR_AIM_LEGS,
                                 RR_AIM_HEAD,RR_AIM_HANDS,RR_AIM_FEET,RR_AIM_FACE};
    int found=0;float best=INFINITY;
    for(int i=0;i<(int)(sizeof(fallback)/sizeof(fallback[0]));++i){
        int area=fallback[i];RR_AIM_PICK candidate;
        if(area==group||(group==RR_AIM_CLOSEST&&area==RR_AIM_FACE)||
           !area_pick(state,p,area,cam,width,height,radius,config,snapshot_at,now,clear,&candidate))continue;
        float score=candidate.dx*candidate.dx+candidate.dy*candidate.dy;
        if(!found||score<best){*out=candidate;*area_out=area;best=score;found=1;}
        if(group!=RR_AIM_CLOSEST)return 1;
    }
    return found;
}
int rr_aim_auto_sampled_point(const RR_PLAYER* p,const RR_CAMERA* camera,int width,int height,
                              float radius,RR_V3* out,int (*clear)(RR_V3,RR_V3),int multipoint){
    if(!p||!out||!camera||!camera->valid||!finite3(camera->pos)||width<1||height<1||
       !(radius>0))return 0;
    BR_Config query={0};query.aa_multipoint=multipoint;RR_AIM_PICK candidate;int area;
    if(!point_pick(NULL,p,RR_AIM_AUTO,camera,width,height,radius,&query,0,0,clear,&candidate,&area))return 0;
    *out=candidate.point;return 1;
}
int rr_aim_auto_point(const RR_PLAYER* p,const RR_CAMERA* camera,int width,int height,
                      float radius,RR_V3* out,int (*clear)(RR_V3,RR_V3)){
    return rr_aim_auto_sampled_point(p,camera,width,height,radius,out,clear,0);
}
RR_AIM_PICK rr_st_pick(RR_ST_STATE* state,const RR_PLAYER* players,int count,
                       const RR_CAMERA* camera,int width,int height,const BR_Config* config,
                       unsigned snapshot_at,unsigned now,int held,int (*clear)(RR_V3,RR_V3)){
    RR_AIM_PICK best={0},locked={0};
    if(!state)return best;
    if(!held||!state->world||!players||count<0||count>RR_MAX_PLAYERS||!camera||!camera->valid||
       !finite3(camera->pos)||width<1||height<1||!config||now-snapshot_at>RR_ST_MAX_AGE_MS){
        state->locked_addr=0;state->area=-1;return best;
    }
    int group=config->aa_bone;
    if(group<0||group>=RR_AIM_GROUP_COUNT)group=RR_AIM_HEAD;
    if(state->group!=group)state->locked_addr=0;
    state->group=group;
    float radius=(float)(config->aa_fov_px>0?config->aa_fov_px:150);
    float priority=INFINITY,locked_priority=INFINITY;
    int best_area=-1,locked_area=-1;
    for(int i=0;i<count;++i){
        const RR_PLAYER* p=players+i;RR_AIM_PICK candidate;int area;
        if(!rr_aim_target_allowed(p,config)||!finite3(p->pos)||now-sample_at(p,snapshot_at)>RR_ST_MAX_AGE_MS||
           !point_pick(state,p,group,camera,width,height,radius,config,snapshot_at,now,clear,&candidate,&area))continue;
        float score=config->aa_closest_first?length2(sub(candidate.point,camera->pos)):
            candidate.dx*candidate.dx+candidate.dy*candidate.dy;
        if(score<priority){best=candidate;best_area=area;priority=score;}
        if(p->addr==state->locked_addr&&p->id==state->locked_id){locked=candidate;locked_area=area;locked_priority=score;}
    }
    /* Keep near ties stable, but re-evaluate the FOV, LOS and exclusions on
     * every call. A held lock cannot follow an invalid or off-screen target. */
    if(locked.player&&locked_priority<=priority*1.15f+(config->aa_closest_first?.25f:16.0f)){best=locked;best_area=locked_area;}
    state->locked_addr=best.player?best.player->addr:0;
    state->locked_id=best.player?best.player->id:0;
    state->area=best_area;
    return best;
}
