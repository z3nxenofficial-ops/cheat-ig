/* Bounded read-only traversal of cameras owned by the replicated buildings. */
#ifndef RR_SECURITY_CAMERA_H
#define RR_SECURITY_CAMERA_H
#include <stddef.h>
#include <string.h>
#include "rr_mem.h"
#include "rr_unity.h"
#include "robrun_sdk_offsets.h"
#include "rr_camera_geometry.h"
static int rr_security_camera_read(uint64_t object,RR_SECURITY_CAMERA* out){
    memset(out,0,sizeof(*out));out->broken=-1;
    if(!u_is(object,"CameraModel"))return 0;
    uint64_t desc=rr_u64(object+RR_OFF_SECURITY_CAMERA_DESC);
    if(!u_is(desc,"LocationCameraDescription")||
       !rr_read(desc+RR_OFF_CAMERA_DESC_ID,&out->id,4)||out->id<0||
       !rr_read(desc+RR_OFF_CAMERA_DESC_POS,&out->pos,sizeof(out->pos))||!rr_camera_point_valid(out->pos))return 0;
    uint64_t flag=rr_u64(object+RR_OFF_SECURITY_CAMERA_BROKEN);unsigned char broken=255;
    if(u_is(flag,"BoolData")&&rr_read(flag+0x18,&broken,1)&&broken<=1)out->broken=broken;
    RR_Q4 q={0};
    if(rr_read(desc+RR_OFF_CAMERA_DESC_ROT,&q,sizeof(q))){
        float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
        if(isfinite(norm)&&fabsf(norm-1)<.03f)
            out->forward=(RR_V3){2*(q.x*q.z+q.w*q.y),2*(q.y*q.z-q.w*q.x),1-2*(q.x*q.x+q.y*q.y)};
    }
    uint64_t array=rr_u64(desc+RR_OFF_CAMERA_DESC_ZONES),length=0;
    if(PL(array)&&rr_read(array+0x18,&length,8)&&length>0&&length<=64){
        int count=length>RR_MAX_CAMERA_ZONES?RR_MAX_CAMERA_ZONES:(int)length;
        RR_CAMERA_ZONE zones[RR_MAX_CAMERA_ZONES];
        if(rr_read(array+0x20,zones,(size_t)count*sizeof(zones[0])))for(int i=0;i<count;++i){
            RR_V3 corners[8];if(rr_camera_zone_corners(zones+i,corners))out->zone[out->zones++]=zones[i];
        }
    }
    return rr_u64(object+RR_OFF_SECURITY_CAMERA_DESC)==desc&&u_is(object,"CameraModel");
}
/* -1 means unavailable; 0 is a successfully observed empty dictionary.
   Keep the nearest cameras when capacity is reached, independent of key order. */
static int rr_security_cameras_read(uint64_t world,RR_V3 origin,RR_SECURITY_CAMERA* out,int capacity){
    if(!out||capacity<=0||capacity>RR_MAX_SECURITY_CAMERAS||!u_is(world,"WorldEntitiesModel"))return -1;
    uint64_t dict=rr_u64(world+RR_OFF_WEM_BUILDINGS),entries=0,length=0;int count=-1,version=0;
    if(!u_is(dict,"Dictionary`2")||!rr_read(dict+0x20,&count,4)||count<0||count>8192||
       !rr_read(dict+0x2C,&version,4))return -1;
    if(!count)return rr_u64(world+RR_OFF_WEM_BUILDINGS)==dict&&u_is(world,"WorldEntitiesModel")?0:-1;
    entries=rr_u64(dict+0x18);
    if(!PL(entries)||!rr_read(entries+0x18,&length,8)||length<(uint64_t)count||length>16384)return -1;
    float distances[RR_MAX_SECURITY_CAMERAS];int written=0,examined=0;
    for(int i=0;i<count;++i){
        unsigned char entry[24];uint64_t building;int32_t id,next;
        if(!rr_read(entries+0x20+(uint64_t)i*24,entry,sizeof(entry)))return -1;
        memcpy(&next,entry+4,4);memcpy(&id,entry+8,4);memcpy(&building,entry+16,8);
        if(next < -1||id<0||!u_is(building,"BuildingModel")||rr_i32(building+RR_OFF_BUILDING_ID)!=id)continue;
        uint64_t cameras=rr_u64(building+RR_OFF_BUILDING_CAMERAS);
        uint64_t list=u_is(cameras,"CamerasModel")?rr_u64(cameras+RR_OFF_SECURITY_CAMERA_LIST):0;
        int size=-1;uint64_t items=0,allocated=0;
        if(!u_is(list,"List`1")||!rr_read(list+0x18,&size,4)||size<0||size>256)continue;
        if(!size)continue;
        items=rr_u64(list+0x10);
        if(!PL(items)||!rr_read(items+0x18,&allocated,8)||allocated<(uint64_t)size||allocated>1024)continue;
        uint64_t objects[256];if(!rr_read(items+0x20,objects,(size_t)size*8))continue;
        for(int j=0;j<size;++j){
            if(++examined>4096)return -1;
            RR_SECURITY_CAMERA camera;if(!rr_security_camera_read(objects[j],&camera))continue;
            int duplicate=0;for(int k=0;k<written;++k)if(out[k].id==camera.id){duplicate=1;break;}
            if(duplicate)continue;
            RR_V3 delta={camera.pos.x-origin.x,camera.pos.y-origin.y,camera.pos.z-origin.z};
            float d=rr_camera_dot(delta,delta);if(!isfinite(d))continue;
            int at=written;
            if(written==capacity){
                at=0;for(int k=1;k<written;++k)if(distances[k]>distances[at])at=k;
                if(d>=distances[at])continue;
            }else ++written;
            out[at]=camera;distances[at]=d;
        }
    }
    if(rr_u64(world+RR_OFF_WEM_BUILDINGS)!=dict||rr_u64(dict+0x18)!=entries||
       rr_i32(dict+0x20)!=count||rr_i32(dict+0x2C)!=version||!u_is(world,"WorldEntitiesModel"))return -1;
    return written;
}
#endif
