#ifndef RR_CAMERA_STATE_H
#define RR_CAMERA_STATE_H
#include <math.h>
#include <string.h>
#include "rr_game.h"

/* Cinemachine CameraState/LensSettings, verified against build 26615022.
 * Decode the exact final pose used by the output camera: corrected position,
 * raw orientation * orientation correction * lens Dutch roll. */
#define RR_CAMERA_STATE_BYTES 0x98u
static int rr_camera_quat_normalize(RR_Q4* q){
    float n=q->x*q->x+q->y*q->y+q->z*q->z+q->w*q->w;
    if(!isfinite(n)||n<.81f||n>1.21f)return 0;
    float s=1.f/sqrtf(n);q->x*=s;q->y*=s;q->z*=s;q->w*=s;return 1;
}
static RR_Q4 rr_camera_quat_multiply(RR_Q4 a,RR_Q4 b){
    return (RR_Q4){a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
                   a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
                   a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,
                   a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
static int rr_camera_state_decode(const unsigned char state[RR_CAMERA_STATE_BYTES],RR_CAMERA* out){
    RR_CAMERA next={0};RR_V3 raw,correction;RR_Q4 orientation,rotation;float dutch;unsigned hints;
    memcpy(&next.fov,state,4);memcpy(&dutch,state+0x10,4);
    memcpy(&raw,state+0x4C,sizeof(raw));memcpy(&orientation,state+0x58,sizeof(orientation));
    memcpy(&correction,state+0x78,sizeof(correction));memcpy(&rotation,state+0x84,sizeof(rotation));
    memcpy(&hints,state+0x94,4);
    if(!isfinite(next.fov)||next.fov<=.5f||next.fov>=179||!isfinite(dutch)||fabsf(dutch)>3600||
       (hints&0x43u)||state[0x30]||!rr_camera_quat_normalize(&orientation)||!rr_camera_quat_normalize(&rotation))return 0;
    next.pos=(RR_V3){raw.x+correction.x,raw.y+correction.y,raw.z+correction.z};
    if(!isfinite(next.pos.x)||!isfinite(next.pos.y)||!isfinite(next.pos.z)||
       fabsf(next.pos.x)>500000||fabsf(next.pos.y)>500000||fabsf(next.pos.z)>500000)return 0;
    RR_Q4 q=rr_camera_quat_multiply(orientation,rotation);
    if(dutch!=0){float a=dutch*.00872664626f;
        q=rr_camera_quat_multiply(q,(RR_Q4){0,0,sinf(a),cosf(a)});}
    if(!rr_camera_quat_normalize(&q))return 0;
    float x=q.x,y=q.y,z=q.z,w=q.w;
    next.rot=q;
    next.right=(RR_V3){1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w)};
    next.up=(RR_V3){2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w)};
    next.fwd=(RR_V3){2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y)};
    next.valid=1;*out=next;return 1;
}
#endif
