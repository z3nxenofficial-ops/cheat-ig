#ifndef RR_FREECAM_H
#define RR_FREECAM_H
#include "rr_game.h"
#include <math.h>
#include <string.h>
typedef struct {RR_SILENT_SOURCE input;uint64_t model,klass,targets[2],target_klass;} RR_FC_SOURCE;
int game_freecam_source(RR_FC_SOURCE* out);
int rr_freecam_update(const RR_FC_SOURCE* source,RR_V3 position,RR_Q4 rotation);
int rr_freecam_disable(void);
void rr_freecam_stop(void);
typedef struct {RR_V3 position,velocity;float yaw,pitch;int valid;} RR_FC_FLIGHT;
static RR_Q4 rr_fc_rotation(const RR_FC_FLIGHT* s){
    float sy=sinf(s->yaw*.5f),cy=cosf(s->yaw*.5f),sp=sinf(s->pitch*.5f),cp=cosf(s->pitch*.5f);
    return (RR_Q4){-cy*sp,sy*cp,sy*sp,cy*cp};
}
static int rr_fc_begin(RR_FC_FLIGHT* s,const RR_CAMERA* camera){
    if(!s||!camera||!camera->valid||!isfinite(camera->fwd.y)||fabsf(camera->fwd.y)>1.001f)return 0;
    memset(s,0,sizeof(*s));s->position=camera->pos;s->yaw=atan2f(camera->fwd.x,camera->fwd.z);
    s->pitch=asinf(fmaxf(-1,fminf(1,camera->fwd.y)));s->valid=1;return 1;
}
static void rr_fc_step(RR_FC_FLIGHT* s,float dt,float dx,float dy,float forward,float right,float up,
                       float speed,float sensitivity,int moving){
    if(!s->valid)return;if(!moving){s->velocity=(RR_V3){0};return;}
    if(!isfinite(dt)||dt<=0)return;if(dt>.05f)dt=.05f;
    s->yaw=remainderf(s->yaw+dx*.0025f*sensitivity,6.28318530718f);
    s->pitch=fmaxf(-1.55334f,fminf(1.55334f,s->pitch-dy*.0025f*sensitivity));
    float cy=cosf(s->yaw),sy=sinf(s->yaw),cp=cosf(s->pitch),sp=sinf(s->pitch);
    RR_V3 target={sy*cp*forward+cy*right,sp*forward+up,cy*cp*forward-sy*right};
    float length=sqrtf(target.x*target.x+target.y*target.y+target.z*target.z);
    if(length>.0001f){float scale=speed/fmaxf(1,length);target.x*=scale;target.y*=scale;target.z*=scale;}
    float decay=expf(-12*dt),travel=(1-decay)/12;
    s->position.x+=target.x*dt+(s->velocity.x-target.x)*travel;
    s->position.y+=target.y*dt+(s->velocity.y-target.y)*travel;
    s->position.z+=target.z*dt+(s->velocity.z-target.z)*travel;
    s->velocity.x=target.x+(s->velocity.x-target.x)*decay;
    s->velocity.y=target.y+(s->velocity.y-target.y)*decay;
    s->velocity.z=target.z+(s->velocity.z-target.z)*decay;
}
#endif
