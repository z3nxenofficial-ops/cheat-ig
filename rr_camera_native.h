#ifndef RR_CAMERA_NATIVE_H
#define RR_CAMERA_NATIVE_H
#include "rr_game.h"
#include <math.h>
#include <string.h>

static void rr_camera_pose_view(const RR_CAMERA* camera,float view[16]){
    memset(view,0,16*sizeof(float));
    view[0]=camera->right.x;view[4]=camera->right.y;view[8]=camera->right.z;
    view[1]=camera->up.x;view[5]=camera->up.y;view[9]=camera->up.z;
    view[2]=-camera->fwd.x;view[6]=-camera->fwd.y;view[10]=-camera->fwd.z;
    view[12]=-(camera->right.x*camera->pos.x+camera->right.y*camera->pos.y+camera->right.z*camera->pos.z);
    view[13]=-(camera->up.x*camera->pos.x+camera->up.y*camera->pos.y+camera->up.z*camera->pos.z);
    view[14]=camera->fwd.x*camera->pos.x+camera->fwd.y*camera->pos.y+camera->fwd.z*camera->pos.z;
    view[15]=1;
}

/* Unity matrices are column-major. Camera-space forward is negative Z.
 * Keep the real projection, including lens shift, rather than rebuilding it
 * from a vertical FOV and the overlay's aspect ratio. */
static int rr_camera_native_decode(const float view[16],const float projection[16],RR_CAMERA* out){
    RR_CAMERA next=*out;
    for(int i=0;i<16;++i)if(!isfinite(view[i])||!isfinite(projection[i]))return 0;
    if(fabsf(view[3])>.001f||fabsf(view[7])>.001f||fabsf(view[11])>.001f||fabsf(view[15]-1)>.001f||
       fabsf(projection[11]+1)>.001f||fabsf(projection[15])>.001f||
       projection[0]<=.001f||projection[5]<=.001f)return 0;
    RR_V3 right={view[0],view[4],view[8]},up={view[1],view[5],view[9]},back={view[2],view[6],view[10]};
    float lengths[]={right.x*right.x+right.y*right.y+right.z*right.z,
                     up.x*up.x+up.y*up.y+up.z*up.z,back.x*back.x+back.y*back.y+back.z*back.z};
    for(int i=0;i<3;++i)if(fabsf(lengths[i]-1)>.02f)return 0;
    if(fabsf(right.x*up.x+right.y*up.y+right.z*up.z)>.01f||
       fabsf(right.x*back.x+right.y*back.y+right.z*back.z)>.01f||
       fabsf(up.x*back.x+up.y*back.y+up.z*back.z)>.01f)return 0;
    next.pos=(RR_V3){-(right.x*view[12]+up.x*view[13]+back.x*view[14]),
                     -(right.y*view[12]+up.y*view[13]+back.y*view[14]),
                     -(right.z*view[12]+up.z*view[13]+back.z*view[14])};
    if(fabsf(next.pos.x)>500000||fabsf(next.pos.y)>500000||fabsf(next.pos.z)>500000)return 0;
    next.right=right;next.up=up;next.fwd=(RR_V3){-back.x,-back.y,-back.z};
    next.fov=atanf(1/projection[5])*114.591559026f;
    for(int col=0;col<4;++col)for(int row=0;row<4;++row){
        float value=0;for(int k=0;k<4;++k)value+=projection[k*4+row]*view[col*4+k];
        if(!isfinite(value))return 0;next.view_projection[col*4+row]=value;
    }
    next.matrix_valid=1;next.valid=1;*out=next;return 1;
}
static int rr_camera_native_project(const RR_CAMERA* cam,const RR_V3* p,int width,int height,float* x,float* y){
    const float* m=cam->view_projection;
    float depth=m[3]*p->x+m[7]*p->y+m[11]*p->z+m[15];
    if(!isfinite(depth)||depth<=.05f||width<=0||height<=0)return 0;
    float nx=(m[0]*p->x+m[4]*p->y+m[8]*p->z+m[12])/depth;
    float ny=(m[1]*p->x+m[5]*p->y+m[9]*p->z+m[13])/depth;
    if(!isfinite(nx)||!isfinite(ny))return 0;
    if(x)*x=(nx*.5f+.5f)*width;if(y)*y=(.5f-ny*.5f)*height;
    return nx>-1.2f&&nx<1.2f&&ny>-1.2f&&ny<1.2f;
}
#endif
