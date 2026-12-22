#ifndef RR_CAMERA_GEOMETRY_H
#define RR_CAMERA_GEOMETRY_H
#include <math.h>
#include "rr_game.h"
typedef char rr_camera_obb_size_must_be_76[(sizeof(RR_CAMERA_ZONE)==76)?1:-1];
static int rr_camera_point_valid(RR_V3 p){
    return isfinite(p.x)&&isfinite(p.y)&&isfinite(p.z)&&
           fabsf(p.x)<200000&&fabsf(p.y)<200000&&fabsf(p.z)<200000;
}
static float rr_camera_dot(RR_V3 a,RR_V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static int rr_camera_zone_corners(const RR_CAMERA_ZONE* z,RR_V3 out[8]){
    if(!z||!rr_camera_point_valid(z->center)||!rr_camera_point_valid(z->half)||
       z->half.x<=0||z->half.y<=0||z->half.z<=0||
       z->half.x>250||z->half.y>250||z->half.z>250)return 0;
    for(int i=0;i<3;++i){
        if(!rr_camera_point_valid(z->axis[i])||fabsf(rr_camera_dot(z->axis[i],z->axis[i])-1)>.03f)return 0;
        for(int j=0;j<i;++j)if(fabsf(rr_camera_dot(z->axis[i],z->axis[j]))>.03f)return 0;
    }
    for(int i=0;i<8;++i){
        float x=(i&1)?z->half.x:-z->half.x,y=(i&2)?z->half.y:-z->half.y,v=(i&4)?z->half.z:-z->half.z;
        out[i]=(RR_V3){z->center.x+z->axis[0].x*x+z->axis[1].x*y+z->axis[2].x*v,
                      z->center.y+z->axis[0].y*x+z->axis[1].y*y+z->axis[2].y*v,
                      z->center.z+z->axis[0].z*x+z->axis[1].z*y+z->axis[2].z*v};
        if(!rr_camera_point_valid(out[i]))return 0;
    }
    return 1;
}
/* Clip in camera space before perspective division, including the near plane.
   Edges crossing the screen or eye plane must not become giant overlay lines. */
static int rr_camera_segment(const RR_CAMERA* c,RR_V3 a,RR_V3 b,int w,int h,float xy[4]){
    if(!c||!c->valid||w<1||h<1||!rr_camera_point_valid(a)||!rr_camera_point_valid(b)||
       !rr_camera_point_valid(c->pos)||!isfinite(c->fov)||c->fov<1||c->fov>175)return 0;
    RR_V3 basis[3]={c->right,c->up,c->fwd};float p[2][3];
    a.x-=c->pos.x;a.y-=c->pos.y;a.z-=c->pos.z;
    b.x-=c->pos.x;b.y-=c->pos.y;b.z-=c->pos.z;
    for(int i=0;i<3;++i){
        float len=sqrtf(rr_camera_dot(basis[i],basis[i]));if(!isfinite(len)||len<.5f||len>1.5f)return 0;
        p[0][i]=rr_camera_dot(a,basis[i])/len;p[1][i]=rr_camera_dot(b,basis[i])/len;
    }
    float ty=tanf(c->fov*.00872664626f),tx=ty*(float)w/h;
    float f[2][5];
    for(int i=0;i<2;++i){float x=p[i][0],y=p[i][1],z=p[i][2];
        f[i][0]=z-.051f;f[i][1]=z*tx-x;f[i][2]=z*tx+x;f[i][3]=z*ty-y;f[i][4]=z*ty+y;
    }
    float first=0,last=1;
    for(int i=0;i<5;++i){
        if(f[0][i]<0&&f[1][i]<0)return 0;
        if((f[0][i]<0)!=(f[1][i]<0)){
            float t=f[0][i]/(f[0][i]-f[1][i]);
            if(f[0][i]<0)first=fmaxf(first,t);else last=fminf(last,t);
        }
    }
    if(first>last)return 0;
    for(int i=0;i<2;++i){
        float t=i?last:first,z=p[0][2]+(p[1][2]-p[0][2])*t;
        float x=p[0][0]+(p[1][0]-p[0][0])*t,y=p[0][1]+(p[1][1]-p[0][1])*t;
        if(z<.05f||!isfinite(z))return 0;
        xy[2*i]=fminf((float)w,fmaxf(0,(.5f+x/(z*tx)*.5f)*w));
        xy[2*i+1]=fminf((float)h,fmaxf(0,(.5f-y/(z*ty)*.5f)*h));
    }
    return 1;
}
#endif
