/* rr_aim.c - Select target points and convert projected errors to mouse counts.
 * Selection uses snapshot data; the caller decides whether to send input.
 */
#include "rr_aim.h"
#include "rr_hitbox.h"
#include "rr_cham_anchors.h"
#include "rr_body_joints.h"
#include "menu_bridge.h"
#include <math.h>
#include <ctype.h>
#include <string.h>
typedef char rr_auto_bone_schema_check[RR_AIM_AUTO==BR_AIM_AUTO_BONE?1:-1];

void rr_aim_config(const BR_Config* source,int silent,BR_Config* out){
    *out=*source;
    if(!silent)return;
    out->aa_fov_px=source->mb_fov_px;out->aa_bone=source->mb_bone;out->aa_dist=source->mb_dist;
    out->aa_target_clan=source->mb_target_clan;out->aa_target_police=source->mb_target_police;
    out->aa_closest_first=source->mb_closest_first;out->aa_los_on=source->mb_los_on;
    out->aa_ignore_downed=source->mb_ignore_downed;
    out->aa_ignore_team=source->mb_ignore_team;out->aa_ignore_party=source->mb_ignore_party;
    out->aa_ignore_civilians=source->mb_ignore_civilians;out->aa_ignore_police=source->mb_ignore_police;
    out->aa_multipoint=source->mb_multipoint;
    out->aa_regions=source->mb_regions;out->aa_bone_interval=source->mb_bone_interval;
    out->aa_weight_head=source->mb_weight_head;out->aa_weight_body=source->mb_weight_body;
    out->aa_weight_arms=source->mb_weight_arms;out->aa_weight_hands=source->mb_weight_hands;
    out->aa_weight_legs=source->mb_weight_legs;out->aa_weight_feet=source->mb_weight_feet;
}
static int role_has(const char* role,const char* part){
    for(int start=0;start<20&&role[start];++start){
        int j=0;while(part[j]&&start+j<20&&role[start+j]&&
            tolower((unsigned char)role[start+j])==part[j])++j;
        if(!part[j])return 1;
    }
    return 0;
}
int rr_aim_target_allowed(const RR_PLAYER* p,const BR_Config* config){
    if(!p||!config||!p->addr||!p->valid||(p->dead&&p->downed!=1)||p->is_vehicle||p->is_loot||p->local||p->hidden_in_object)return 0;
    /* Missing replication is not evidence of a knockout. Stance and vehicle
       occupancy are independent of the explicit KnockedOut phase. */
    if(config->aa_ignore_downed&&p->downed==1)return 0;
    if(config->aa_ignore_party&&(p->relationships&RR_REL_PARTY))return 0;
    if(config->aa_ignore_team&&(p->relationships&RR_REL_TEAM))return 0;
    if(!p->role[0]&&(config->aa_ignore_civilians||config->aa_ignore_police))return 0;
    if(config->aa_ignore_police&&(role_has(p->role,"cop")||role_has(p->role,"police")))return 0;
    if(config->aa_ignore_civilians&&(role_has(p->role,"civilian")||role_has(p->role,"citizen")||role_has(p->role,"hubber")||role_has(p->role,"settler")))return 0;
    return rr_relationship_allowed(p->relationships,config->aa_target_clan,config->aa_target_police);
}

RR_AIM_PICK rr_aim_pick(const RR_PLAYER* players, int count, const RR_CAMERA* camera,
                       int width, int height, const BR_Config* config,
                       uint64_t locked_addr, int32_t locked_id, int (*clear)(RR_V3, RR_V3)) {
    RR_AIM_PICK best = {0};
    if(!players||count<0||count>RR_MAX_PLAYERS||!camera||!camera->valid||!config||width<1||height<1)return best;
    float best_priority = INFINITY, best_d2 = INFINITY;
    float cx = width * 0.5f, cy = height * 0.5f;
    float radius = (float)(config->aa_fov_px > 0 ? config->aa_fov_px : 150);
    float limit = locked_addr ? INFINITY : radius * radius;
    int group = config->aa_bone;
    for (int i = 0; i < count; ++i) {
        const RR_PLAYER* p = &players[i];
        if (locked_addr && (p->addr != locked_addr || p->id != locked_id)) continue;
        if (!rr_aim_target_allowed(p,config)) continue;
        if (!isfinite(p->dist) || (config->aa_dist > 0 && p->dist > (float)config->aa_dist)) continue;

        float sx, sy;
        RR_V3 point;
        int have_point=config->aa_regions?
            rr_aim_configured_point(p,camera,width,height,locked_addr?INFINITY:radius,config,&point,clear):
            config->aa_multipoint&&group!=RR_AIM_AUTO?
            rr_hitbox_pick(p,group,camera,width,height,locked_addr?INFINITY:radius,&point,clear):group==RR_AIM_AUTO?
            rr_aim_auto_sampled_point(p,camera,width,height,locked_addr?INFINITY:radius,&point,clear,config->aa_multipoint):
            rr_aim_point(p,group,camera,width,height,&point);
        if (!have_point ||
            !game_w2s(camera, &point, width, height, &sx, &sy)) continue;
        float dx = sx - cx, dy = sy - cy;
        float d2 = dx*dx + dy*dy;
        if (!isfinite(d2) || d2 > limit) continue;
        /* Keep acquisition outside the FOV cheap. If the nearest member is
         * blocked, search the same area for another visible joint. */
        if (clear && clear(camera->pos,point)!=1) {
            if(config->aa_regions)continue; /* A mask cannot fall through to unchecked regions. */
            if (!rr_aim_visible_point(p,group,camera,width,height,&point,clear) ||
                !game_w2s(camera,&point,width,height,&sx,&sy)) continue;
            dx=sx-cx; dy=sy-cy; d2=dx*dx+dy*dy;
            if (!isfinite(d2) || d2>limit) continue;
        }
        float priority = config->aa_closest_first ? p->dist : d2;
        if (priority < best_priority || (priority == best_priority && d2 < best_d2)) {
            best = (RR_AIM_PICK){p, point, dx, dy};
            best_priority = priority;
            best_d2 = d2;
        }
        if (locked_addr) break;
    }
    return best;
}

static float aim_response_ms(int smooth) {
    if(smooth<=0)return 0;
    float t=(fminf(100.f,(float)smooth)-1.f)/99.f;
    return .25f+399.75f*t*t;
}

static float calibrated_response_ms(int smooth){
    return 12.0f+8.0f*fmaxf(1.0f,fminf(10.0f,(float)smooth));
}
int rr_aim_motion_point(RR_V3 point,RR_V3 position,RR_V3 previous,
                       unsigned sample_ms,unsigned age_ms,int smooth,RR_V3* out){
    if(!out||sample_ms<10||sample_ms>80||age_ms>50)return 0;
    float vx=(position.x-previous.x)*1000.0f/sample_ms;
    float vz=(position.z-previous.z)*1000.0f/sample_ms;
    float speed=hypotf(vx,vz);
    if(!(speed>=0.35f&&speed<=12.0f))return 0;
    float seconds=fminf(0.065f,(calibrated_response_ms(smooth)+age_ms)*0.001f);
    seconds=fminf(seconds,0.55f/speed);
    *out=(RR_V3){point.x+vx*seconds,point.y,point.z+vz*seconds};return 1;
}
static int calibrated_axis(float error,float gain,float limit,float* carry){
    if(fabsf(error)<0.75f){*carry=0.0f;return 0;}
    if(error**carry<0.0f)*carry=0.0f;
    float step=fmaxf(-limit,fminf(limit,error*gain+*carry));
    int counts=(int)step;*carry=step-counts;return counts;
}
void rr_aim_calibrated_step(RR_AIM_STEER* state,float dx,float dy,float fov,int height,
                           int smooth,int calibration,unsigned elapsed_ms,int firing,int* mx,int* my){
    *mx=*my=0;
    if(!isfinite(dx)||!isfinite(dy)||!(fov>10.0f&&fov<170.0f)||height<16){
        *state=(RR_AIM_STEER){0};return;
    }
    float scale=(1080.0f/height)*(tanf(fov*3.14159265f/360.0f)/0.57735027f);
    if(calibration<=0)calibration=100;
    float calib=(float)calibration/100.0f;scale*=calib;
    float limit=fmaxf(8.0f,32.0f*calib);
    float dt=(float)(elapsed_ms>24?24:elapsed_ms);
    float response=calibrated_response_ms(smooth);
    float gain=smooth<=0?1.0f:1.0f-expf(-dt/response);
    float vertical_gain=smooth<=0?1.0f:(firing?1.0f-expf(-dt/(response*0.8f)):gain);
    *mx=calibrated_axis(dx*scale,gain,limit,&state->carry_x);
    *my=calibrated_axis(dy*scale,vertical_gain,limit,&state->carry_y);
}
int rr_aim_calibration(float yaw_delta,unsigned counts,int* calibration){
    if(!calibration||!counts||!isfinite(yaw_delta)||fabsf(yaw_delta)<=0.05f)return 0;
    /* d(angle)/d(pixel) at the projection centre, 1080p and vertical FOV 60. */
    float degrees_per_reference_pixel=(2.0f*0.57735027f/1080.0f)*57.2957795f;
    float value=degrees_per_reference_pixel*counts/fabsf(yaw_delta)*100.0f;
    if(!isfinite(value)||value<10.0f||value>2000.0f)return 0;
    *calibration=(int)lroundf(value);return 1;
}

int rr_aim_frame_ready(RR_AIM_INPUT* state,const RR_CAMERA* camera,unsigned now){
    if(!state||!camera||!camera->valid)return 0;
    if(state->camera_source!=camera->model_source||
       (state->have_frame&&(int32_t)(camera->frame_id-state->frame)<0)){
        *state=(RR_AIM_INPUT){0};state->camera_source=camera->model_source;
    }
    if(state->have_frame&&state->frame==camera->frame_id)return 0;
    if(state->pending&&!memcmp(&camera->rot,&state->sent_rotation,sizeof(camera->rot))&&
       camera->frame_id-state->sent_frame<2&&now-state->sent_at<50)return 0;
    state->frame=camera->frame_id;state->have_frame=1;state->pending=0;return 1;
}

void rr_aim_input_sent(RR_AIM_INPUT* state,const RR_CAMERA* camera,unsigned now){
    state->sent_frame=camera->frame_id;state->sent_rotation=camera->rot;
    state->sent_at=now;state->pending=1;
}

static int aim_axis(float error, float gain, float limit, float* carry) {
    if (fabsf(error) < .0001f) {
        *carry = 0.0f;
        return 0;
    }
    if (error * *carry < 0.0f) *carry = 0.0f;
    float step = fmaxf(-limit, fminf(limit, error * gain + *carry));
    int counts = (int)step;
    *carry = step - counts;
    return counts;
}

static void aim_angles(RR_AIM_STEER* state,float yaw,float pitch,int smooth,
                        float degrees_per_count,unsigned elapsed_ms,int* mx,int* my){
    *mx = *my = 0;
    if (!isfinite(yaw) || !isfinite(pitch) ||
        !isfinite(degrees_per_count)||degrees_per_count<.00001f||degrees_per_count>10.f) {
        *state = (RR_AIM_STEER){0};
        return;
    }
    float dt=(float)(elapsed_ms>100?100:elapsed_ms);
    float response = aim_response_ms(smooth);
    float gain=smooth<=0?1.f:1.f-expf(-dt/response);
    if(smooth<=0){
        *mx=(int)lroundf(fmaxf(-32767.f,fminf(32767.f,yaw/degrees_per_count)));
        *my=(int)lroundf(fmaxf(-32767.f,fminf(32767.f,pitch/degrees_per_count)));
        state->carry_x=state->carry_y=0;return;
    }
    *mx=aim_axis(yaw/degrees_per_count,gain,32767.f,&state->carry_x);
    *my=aim_axis(pitch/degrees_per_count,gain,32767.f,&state->carry_y);
}

void rr_aim_step(RR_AIM_STEER* state,float dx,float dy,float fov,int height,
                 int smooth,float degrees_per_count,unsigned elapsed_ms,int* mx,int* my){
    if(!isfinite(dx)||!isfinite(dy)||!(fov>.5f&&fov<179.f)||height<16){
        *mx=*my=0;*state=(RR_AIM_STEER){0};return;
    }
    float focal=(float)height*.5f/tanf(fov*.00872664626f);
    aim_angles(state,atanf(dx/focal)*57.2957795f,
               atanf(dy/hypotf(focal,dx))*57.2957795f,
               smooth,degrees_per_count,elapsed_ms,mx,my);
}

void rr_aim_track_step(RR_AIM_STEER* state,RR_V3 point,const RR_CAMERA* camera,
                       int smooth,float degrees_per_count,unsigned elapsed_ms,int* mx,int* my){
    *mx=*my=0;
    if(!camera||!camera->valid){*state=(RR_AIM_STEER){0};return;}
    RR_V3 d={point.x-camera->pos.x,point.y-camera->pos.y,point.z-camera->pos.z};
    RR_V3 f=camera->fwd;
    float horizontal=hypotf(d.x,d.z),view_horizontal=hypotf(f.x,f.z);
    float forward=d.x*f.x+d.y*f.y+d.z*f.z;
    if(!isfinite(horizontal)||!isfinite(view_horizontal)||!isfinite(forward)||
       horizontal<.00001f||view_horizontal<.00001f||forward<=.05f){
        *state=(RR_AIM_STEER){0};return;
    }
    float yaw=remainderf((atan2f(d.x,d.z)-atan2f(f.x,f.z))*57.2957795f,360.f);
    float pitch=(atan2f(-d.y,horizontal)-atan2f(-f.y,view_horizontal))*57.2957795f;
    aim_angles(state,yaw,pitch,smooth,degrees_per_count,elapsed_ms,mx,my);
}

int rr_aim_bone_in_group(int group, int bone) {
    if (bone<0 || bone>=RR_CHAM_BONES) return 0;
    switch (group) {
    case RR_AIM_HEAD: return bone>=RR_RIG_M_HEAD_1_JNT && bone<=RR_RIG_M_TONGUE_3_JNT;
    case RR_AIM_NECK: return bone==RR_RIG_M_NECK_JNT || bone==RR_RIG_L_ARM_0_JNT || bone==RR_RIG_R_ARM_0_JNT;
    case RR_AIM_CHEST: return bone==RR_RIG_M_SPINE_2_JNT || bone==RR_RIG_M_SPINE_3_JNT;
    case RR_AIM_PELVIS: return bone==RR_RIG_M_SPINE_1_JNT || bone==RR_RIG_L_LEG_1_JNT || bone==RR_RIG_R_LEG_1_JNT;
    case RR_AIM_ARMS: return (bone>=RR_RIG_L_ARM_0_JNT && bone<=RR_RIG_L_ARM_3_JNT) ||
                            (bone>=RR_RIG_R_ARM_0_JNT && bone<=RR_RIG_R_ARM_3_JNT) ||
                            bone==RR_RIG_L_ARMTWIST_JNT || bone==RR_RIG_R_ARMTWIST_JNT;
    case RR_AIM_LEGS: return (bone>=RR_RIG_L_LEG_1_JNT && bone<=RR_RIG_L_LEG_3_JNT) ||
                            (bone>=RR_RIG_R_LEG_1_JNT && bone<=RR_RIG_R_LEG_3_JNT);
    case RR_AIM_FACE: return bone>=RR_RIG_L_EYELIDUP_JNT && bone<=RR_RIG_M_TONGUE_3_JNT;
    case RR_AIM_HANDS: return (bone>=RR_RIG_L_ARM_3_JNT && bone<=RR_RIG_L_THUMB_3_JNT) ||
                             (bone>=RR_RIG_R_ARM_3_JNT && bone<=RR_RIG_R_THUMB_3_JNT);
    case RR_AIM_FEET: return (bone>=RR_RIG_L_LEG_3_JNT && bone<=RR_RIG_L_FOOT_2_JNT) ||
                            (bone>=RR_RIG_R_LEG_3_JNT && bone<=RR_RIG_R_FOOT_2_JNT);
    case RR_AIM_CLOSEST: return rr_rig_is_body_joint(bone);
    default: return 0;
    }
}

static int full_rig_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam,
                          int width, int height, RR_V3* out, int (*clear)(RR_V3, RR_V3)) {
    if (!cam || !cam->valid || width<1 || height<1 || p->nbones!=RR_CHAM_BONES) return 0;
    int found=0; float best=INFINITY;
    for (int bone=0;bone<RR_CHAM_BONES;++bone) {
        if (!rr_aim_bone_in_group(group,bone)) continue;
        RR_V3 point={p->bone[bone][0],p->bone[bone][1],p->bone[bone][2]};
        float dx=point.x-p->pos.x,dy=point.y-p->pos.y,dz=point.z-p->pos.z,x,y;
        if (!isfinite(dx) || !isfinite(dy) || !isfinite(dz) || dx*dx+dy*dy+dz*dz>36.0f ||
            !game_w2s(cam,&point,width,height,&x,&y) || !isfinite(x) || !isfinite(y)) continue;
        float sx=x-width*.5f,sy=y-height*.5f,score=sx*sx+sy*sy;
        if (score>=best || !isfinite(score) || (clear && !clear(cam->pos,point))) continue;
        *out=point; best=score; found=1;
    }
    return found;
}

static int mesh_anchor(const RR_PLAYER* p, int index, RR_V3* out) {
    if (!p->cham_valid || index<0 || index>=12) return 0;
    const RR_CHAM_ANCHOR* a=&rr_cham_anchors[index];
    const float* m=p->cham_skin[a->bone];
    out->x=m[0]*a->p[0]+m[1]*a->p[1]+m[2]*a->p[2]+m[3];
    out->y=m[4]*a->p[0]+m[5]*a->p[1]+m[6]*a->p[2]+m[7];
    out->z=m[8]*a->p[0]+m[9]*a->p[1]+m[10]*a->p[2]+m[11];
    float dx=out->x-p->pos.x,dy=out->y-p->pos.y,dz=out->z-p->pos.z;
    return isfinite(dx) && isfinite(dy) && isfinite(dz) && dx*dx+dy*dy+dz*dz<36.0f;
}

static RR_V3 group_point(const RR_PLAYER* p, int group) {
    RR_V3 joint;
    if (mesh_anchor(p,group,&joint)) return joint;
    int idx = p->bone_group[group];
    if (p->nbones > 0 && p->nbones <= RR_MAX_BONES && idx >= 0 && idx < p->nbones) {
        RR_V3 v = { p->bone[idx][0], p->bone[idx][1], p->bone[idx][2] };
        return v;
    }
    /* When the game has not created the skeleton, estimate from the character
     * origin. These are position estimates, not measured bone transforms. */
    static const float standing[4] = { 1.65f, 1.48f, 1.20f, 0.88f };
    static const float crouched[4] = { 1.00f, 0.90f, 0.72f, 0.48f };
    RR_V3 v = p->pos;
    v.y += p->crouch == 1 ? crouched[group] : standing[group];
    return v;
}

static int limb_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam, int width, int height,
                      RR_V3* out, int (*clear)(RR_V3, RR_V3)) {
    int start=group==5?4:8,found=0; float best=0;
    for (int side=0;side<2;++side) {
        RR_V3 a,b; float x,y;
        if (!mesh_anchor(p,start+side*2,&a) || !mesh_anchor(p,start+side*2+1,&b)) continue;
        RR_V3 mid={(a.x+b.x)*0.5f,(a.y+b.y)*0.5f,(a.z+b.z)*0.5f};
        if (!game_w2s(cam,&mid,width,height,&x,&y)) continue;
        float dx=x-width*0.5f,dy=y-height*0.5f,dist=dx*dx+dy*dy;
        if ((!found || dist<best) && (!clear || clear(cam->pos,mid))) {
            *out=mid;best=dist;found=1;
        }
    }
    return found;
}

static int measured_head_joint(const RR_PLAYER* p,int index,RR_V3* out){
    if(index<0||index>=p->nbones||index>=RR_MAX_BONES)return 0;
    RR_V3 point={p->bone[index][0],p->bone[index][1],p->bone[index][2]};
    float x=point.x-p->pos.x,y=point.y-p->pos.y,z=point.z-p->pos.z;
    float distance2=x*x+y*y+z*z;
    if(!isfinite(distance2)||distance2<.0025f||distance2>36.f)return 0;
    *out=point;return 1;
}

static int manual_head_point(const RR_PLAYER* p,RR_V3* out){
    if(p->nbones<1||p->nbones>RR_MAX_BONES)return 0;
    /* A missing crown helper must not make a valid head untargetable.
     * Keep all fallbacks in the measured head region; never use a torso,
     * arbitrary animated facial joint or estimated standing-height marker. */
    if(p->full_rig){
        if(p->nbones!=RR_CHAM_BONES)return 0;
        RR_V3 head={0},top,left,right;int have_head=measured_head_joint(p,RR_RIG_M_HEAD_1_JNT,&head);
        if(have_head&&measured_head_joint(p,RR_RIG_M_HEAD_2_JNT,&top)){
            float x=head.x-top.x,y=head.y-top.y,z=head.z-top.z,span=x*x+y*y+z*z;
            if(span>=.0025f&&span<=.25f){
                *out=(RR_V3){(head.x+top.x)*.5f,(head.y+top.y)*.5f,(head.z+top.z)*.5f};return 1;
            }
        }
        if(measured_head_joint(p,RR_RIG_L_HEAD01_EYE_JNT,&left)&&
           measured_head_joint(p,RR_RIG_R_HEAD01_EYE_JNT,&right)){
            float x=left.x-right.x,y=left.y-right.y,z=left.z-right.z;
            float span=x*x+y*y+z*z;
            RR_V3 centre={(left.x+right.x)*.5f,(left.y+right.y)*.5f,(left.z+right.z)*.5f};
            x=centre.x-head.x;y=centre.y-head.y;z=centre.z-head.z;
            if(span>=.0001f&&span<=.04f&&(!have_head||x*x+y*y+z*z<=.25f)){
                *out=centre;return 1;
            }
        }
        if(have_head){*out=head;return 1;}
        return 0;
    }
    RR_V3 head,top;int index=p->bone_group[0];
    if(!measured_head_joint(p,index,&head))return 0;
    if(p->nbones==7&&index==5&&measured_head_joint(p,6,&top)){
        float x=head.x-top.x,y=head.y-top.y,z=head.z-top.z,span=x*x+y*y+z*z;
        if(span>=.0025f&&span<=.25f){
            *out=(RR_V3){(head.x+top.x)*.5f,(head.y+top.y)*.5f,(head.z+top.z)*.5f};return 1;
        }
    }
    *out=head;return 1;
}

int rr_aim_visible_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam,
                         int width, int height, RR_V3* out, int (*clear)(RR_V3, RR_V3)) {
    if (!p || !out || (clear && !cam)) return 0;
    if(group==RR_AIM_AUTO)return rr_aim_auto_point(p,cam,width,height,INFINITY,out,clear);
    if (group < 0 || group >= RR_AIM_GROUP_COUNT) group = RR_AIM_HEAD;
    if(group==RR_AIM_HEAD)return manual_head_point(p,out)&&(!clear||clear(cam->pos,*out));
    if (p->full_rig) return full_rig_point(p,group,cam,width,height,out,clear);
    if (group>=RR_AIM_FACE) return 0;
    if (group>=5) return limb_point(p,group,cam,width,height,out,clear);
    if (group != 4) {
        *out = group_point(p, group);
        return !clear || clear(cam->pos,*out);
    }
    int found = 0; float best = 0;
    for (int i = 0; i < 6; ++i) {
        RR_V3 point; float x, y;
        if (i<4) point=group_point(p,i);
        else if (!limb_point(p,i+1,cam,width,height,&point,clear)) continue;
        if (!game_w2s(cam, &point, width, height, &x, &y)) continue;
        float dx = x - width * 0.5f, dy = y - height * 0.5f;
        float d = dx*dx + dy*dy;
        if ((!found || d < best) && (i >= 4 || !clear || clear(cam->pos,point))) {
            *out = point; best = d; found = 1;
        }
    }
    return found;
}

int rr_aim_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam,
                 int width, int height, RR_V3* out) {
    return rr_aim_visible_point(p,group,cam,width,height,out,0);
}
