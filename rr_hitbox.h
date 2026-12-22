/* Rig-derived sampling volumes, not authoritative game colliders.
 * Pure snapshot geometry shared by selection and debug rendering. */
#ifndef RR_HITBOX_H
#define RR_HITBOX_H
#include "rr_aim.h"
#include <math.h>

#define RR_HITBOX_MAX 24
#define RR_HITBOX_SAMPLES 27
typedef struct { int group; RR_V3 center,axis[3]; } RR_HITBOX;
static RR_V3 hbx_add(RR_V3 a,RR_V3 b){return (RR_V3){a.x+b.x,a.y+b.y,a.z+b.z};}
static RR_V3 hbx_sub(RR_V3 a,RR_V3 b){return (RR_V3){a.x-b.x,a.y-b.y,a.z-b.z};}
static RR_V3 hbx_mul(RR_V3 a,float k){return (RR_V3){a.x*k,a.y*k,a.z*k};}
static float hbx_dot(RR_V3 a,RR_V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static RR_V3 hbx_cross(RR_V3 a,RR_V3 b){return (RR_V3){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
static int hbx_joint(const RR_PLAYER* p,int bone,RR_V3* out){
    if(bone<0||bone>=p->nbones||bone>=RR_MAX_BONES)return 0;
    RR_V3 v={p->bone[bone][0],p->bone[bone][1],p->bone[bone][2]},d=hbx_sub(v,p->pos);
    float distance=hbx_dot(d,d);
    if(!isfinite(distance)||distance>36.f||distance<.000001f)return 0;
    *out=v;return 1;
}
static RR_V3 hbx_position(const RR_HITBOX* b,float x,float y,float z){
    return hbx_add(b->center,hbx_add(hbx_mul(b->axis[0],x),hbx_add(hbx_mul(b->axis[1],y),hbx_mul(b->axis[2],z))));
}
static int hbx_segment(const RR_PLAYER* p,int group,int a,int b,float width,RR_HITBOX* out){
    RR_V3 start,end;
    if(!hbx_joint(p,a,&start)||!hbx_joint(p,b,&end))return 0;
    RR_V3 delta=hbx_sub(end,start);float length=sqrtf(hbx_dot(delta,delta));
    if(!isfinite(length)||length<.015f||length>1.2f)return 0;
    RR_V3 up=hbx_mul(delta,1.f/length);
    RR_V3 basis=fabsf(up.y)<.9f?(RR_V3){0,1,0}:(RR_V3){1,0,0};
    RR_V3 right=hbx_cross(up,basis);right=hbx_mul(right,1.f/sqrtf(hbx_dot(right,right)));
    *out=(RR_HITBOX){group,hbx_mul(hbx_add(start,end),.5f),
        {hbx_mul(right,length*width),hbx_mul(delta,.5f),hbx_mul(hbx_cross(right,up),length*width)}};
    return 1;
}
static int rr_hitbox_build(const RR_PLAYER* p,RR_HITBOX out[RR_HITBOX_MAX]){
    if(!p||!out||p->nbones<1||p->nbones>RR_MAX_BONES)return 0;
    int count=0;
    if(p->full_rig&&p->nbones!=RR_CHAM_BONES)return 0;
    int head=p->full_rig?RR_RIG_M_HEAD_1_JNT:p->bone_group[0];
    int crown=p->full_rig?RR_RIG_M_HEAD_2_JNT:(p->nbones==7&&head==5?6:-1);
    RR_V3 primary,top;
    int have_head=hbx_joint(p,head,&primary),have_top=hbx_joint(p,crown,&top);
    float span=have_head&&have_top?sqrtf(hbx_dot(hbx_sub(top,primary),hbx_sub(top,primary))):0;
    int skinned_head=0;
    if(p->full_rig&&p->cham_valid&&have_head){
        /* Trimmed head-weighted reference mesh bounds, transformed by the live
         * head skin matrix. An optional crown helper is not a skull axis. */
        const float* m=p->cham_skin[RR_RIG_M_HEAD_1_JNT];
        RR_V3 center={m[0]*.0012f+m[1]*1.696f+m[2]*.0181f+m[3],
                      m[4]*.0012f+m[5]*1.696f+m[6]*.0181f+m[7],
                      m[8]*.0012f+m[9]*1.696f+m[10]*.0181f+m[11]};
        RR_V3 axes[3]={{m[0]*.087f,m[4]*.087f,m[8]*.087f},
                       {m[1]*.096f,m[5]*.096f,m[9]*.096f},
                       {m[2]*.103f,m[6]*.103f,m[10]*.103f}};
        float delta=hbx_dot(hbx_sub(center,primary),hbx_sub(center,primary));
        float x=hbx_dot(axes[0],axes[0]),y=hbx_dot(axes[1],axes[1]),z=hbx_dot(axes[2],axes[2]);
        if(isfinite(delta)&&delta<.09f&&x>.002f&&x<.03f&&y>.002f&&y<.04f&&z>.002f&&z<.04f){
            out[count++]=(RR_HITBOX){RR_AIM_HEAD,center,{axes[0],axes[1],axes[2]}};skinned_head=1;
        }
    }
    if(!skinned_head&&span>=.05f&&span<=.5f&&hbx_segment(p,RR_AIM_HEAD,head,crown,.44f,out+count)){
        /* Interior rings are rotation invariant around the measured head axis. */
        ++count;
    }else if(!skinned_head&&have_head){
        out[count++]=(RR_HITBOX){RR_AIM_HEAD,primary,{{0},{0},{0}}};
    }else if(!skinned_head&&p->full_rig){
        RR_V3 left,right;
        if(hbx_joint(p,RR_RIG_L_HEAD01_EYE_JNT,&left)&&hbx_joint(p,RR_RIG_R_HEAD01_EYE_JNT,&right)){
            float d=hbx_dot(hbx_sub(left,right),hbx_sub(left,right));
            if(d>=.0001f&&d<=.04f)out[count++]=(RR_HITBOX){RR_AIM_HEAD,hbx_mul(hbx_add(left,right),.5f),{{0},{0},{0}}};
        }
    }
    if(!p->full_rig){
        /* A shortened chain supplies measured centres, never guessed standing heights. */
        if(!p->mesh_bones)return count;
        for(int group=RR_AIM_NECK;group<=RR_AIM_PELVIS;++group){
            RR_V3 v;if(hbx_joint(p,p->bone_group[group],&v))out[count++]=(RR_HITBOX){group,v,{{0},{0},{0}}};
        }
        return count;
    }
    static const struct {int group,a,b;float width;} segments[]={
        {RR_AIM_NECK,RR_RIG_M_NECK_JNT,RR_RIG_M_HEAD_1_JNT,.34f},
        {RR_AIM_CHEST,RR_RIG_M_SPINE_2_JNT,RR_RIG_M_SPINE_3_JNT,.72f},
        {RR_AIM_CHEST,RR_RIG_M_SPINE_3_JNT,RR_RIG_M_NECK_JNT,.72f},
        {RR_AIM_NECK,RR_RIG_M_NECK_JNT,RR_RIG_L_ARM_1_JNT,.24f},
        {RR_AIM_NECK,RR_RIG_M_NECK_JNT,RR_RIG_R_ARM_1_JNT,.24f},
        {RR_AIM_PELVIS,RR_RIG_M_SPINE_1_JNT,RR_RIG_M_SPINE_2_JNT,.62f},
        {RR_AIM_PELVIS,RR_RIG_L_LEG_1_JNT,RR_RIG_R_LEG_1_JNT,.60f},
        {RR_AIM_ARMS,RR_RIG_L_ARM_1_JNT,RR_RIG_L_ARM_2_JNT,.18f},
        {RR_AIM_ARMS,RR_RIG_L_ARM_2_JNT,RR_RIG_L_ARM_3_JNT,.17f},
        {RR_AIM_ARMS,RR_RIG_R_ARM_1_JNT,RR_RIG_R_ARM_2_JNT,.18f},
        {RR_AIM_ARMS,RR_RIG_R_ARM_2_JNT,RR_RIG_R_ARM_3_JNT,.17f},
        {RR_AIM_LEGS,RR_RIG_L_LEG_1_JNT,RR_RIG_L_LEG_2_JNT,.23f},
        {RR_AIM_LEGS,RR_RIG_L_LEG_2_JNT,RR_RIG_L_LEG_3_JNT,.18f},
        {RR_AIM_LEGS,RR_RIG_R_LEG_1_JNT,RR_RIG_R_LEG_2_JNT,.23f},
        {RR_AIM_LEGS,RR_RIG_R_LEG_2_JNT,RR_RIG_R_LEG_3_JNT,.18f},
        {RR_AIM_HANDS,RR_RIG_L_ARM_3_JNT,RR_RIG_L_MIDDLE_1_JNT,.42f},
        {RR_AIM_HANDS,RR_RIG_R_ARM_3_JNT,RR_RIG_R_MIDDLE_1_JNT,.42f},
        {RR_AIM_FEET,RR_RIG_L_LEG_3_JNT,RR_RIG_L_FOOT_2_JNT,.30f},
        {RR_AIM_FEET,RR_RIG_R_LEG_3_JNT,RR_RIG_R_FOOT_2_JNT,.30f},
        {RR_AIM_FACE,RR_RIG_L_HEAD01_EYE_JNT,RR_RIG_R_HEAD01_EYE_JNT,.45f}
    };
    for(int i=0;i<(int)(sizeof(segments)/sizeof(segments[0]))&&count<RR_HITBOX_MAX;++i)
        if(hbx_segment(p,segments[i].group,segments[i].a,segments[i].b,segments[i].width,out+count))++count;
    /* Optional endpoints may be absent. Retain a measured joint in that area;
     * never make a missing finger or toe remove an otherwise valid limb. */
    static const int fallback[][3]={
        {RR_AIM_NECK,RR_RIG_M_NECK_JNT,-1},
        {RR_AIM_CHEST,RR_RIG_M_SPINE_3_JNT,RR_RIG_M_SPINE_2_JNT},
        {RR_AIM_PELVIS,RR_RIG_M_SPINE_1_JNT,-1},
        {RR_AIM_ARMS,RR_RIG_L_ARM_1_JNT,RR_RIG_R_ARM_1_JNT},
        {RR_AIM_LEGS,RR_RIG_L_LEG_1_JNT,RR_RIG_R_LEG_1_JNT},
        {RR_AIM_HANDS,RR_RIG_L_ARM_3_JNT,RR_RIG_R_ARM_3_JNT},
        {RR_AIM_FEET,RR_RIG_L_FOOT_1_JNT,RR_RIG_R_FOOT_1_JNT}
    };
    for(int i=0;i<(int)(sizeof(fallback)/sizeof(fallback[0]));++i){
        int present=0;for(int j=0;j<count;++j)if(out[j].group==fallback[i][0])present=1;
        if(present)continue;
        for(int side=1;side<=2&&count<RR_HITBOX_MAX;++side){
            RR_V3 v;if(hbx_joint(p,fallback[i][side],&v))out[count++]=(RR_HITBOX){fallback[i][0],v,{{0},{0},{0}}};
        }
    }
    return count;
}
static int rr_hitbox_samples(const RR_HITBOX* b,RR_V3 out[RR_HITBOX_SAMPLES]){
    out[0]=b->center;
    if(hbx_dot(b->axis[1],b->axis[1])<.000001f)return 1;
    int count=1;
    out[count++]=hbx_position(b,0,-.65f,0);out[count++]=hbx_position(b,0,.65f,0);
    for(int slice=-1;slice<=1;++slice){
        float y=slice*.55f,radius=slice?.56f:.72f;
        for(int ring=0;ring<8;++ring){
            float angle=ring*.7853981634f;
            out[count++]=hbx_position(b,cosf(angle)*radius,y,sinf(angle)*radius);
        }
    }
    return count;
}
static int hbx_matches(int wanted,int actual){
    return wanted==actual||wanted==RR_AIM_CLOSEST||wanted==RR_AIM_AUTO;
}
static inline int rr_hitbox_pick(const RR_PLAYER* p,int group,const RR_CAMERA* cam,int width,int height,
                          float radius,RR_V3* out,int (*clear)(RR_V3,RR_V3)){
    if(!cam||!cam->valid||!out||width<1||height<1||!(radius>0))return 0;
    RR_HITBOX boxes[RR_HITBOX_MAX];int count=rr_hitbox_build(p,boxes),found=0;
    float best=radius*radius;
    for(int i=0;i<count;++i){
        if(!hbx_matches(group,boxes[i].group))continue;
        RR_V3 points[RR_HITBOX_SAMPLES];int samples=rr_hitbox_samples(boxes+i,points);
        for(int j=0;j<samples;++j){
            float x,y;if(!game_w2s(cam,points+j,width,height,&x,&y)||!isfinite(x)||!isfinite(y)||x<0||y<0||x>=width||y>=height)continue;
            float dx=x-width*.5f,dy=y-height*.5f,score=dx*dx+dy*dy;
            if(!isfinite(score)||score>best||(found&&score==best)||(clear&&clear(cam->pos,points[j])!=1))continue;
            best=score;*out=points[j];found=1;
        }
    }
    return found;
}
#endif
