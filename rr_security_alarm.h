/* Read-only alarm control panels from the current replicated world. */
#ifndef RR_SECURITY_ALARM_H
#define RR_SECURITY_ALARM_H
#include <string.h>
#include "rr_mem.h"
#include "rr_unity.h"
#include "robrun_sdk_offsets.h"
#include "rr_camera_geometry.h"
static int rr_alarm_boxes_read(uint64_t world,RR_V3 origin,RR_ALARM_BOX* out,int capacity){
    if(!out||capacity<1||capacity>RR_MAX_ALARM_BOXES||!u_is(world,"WorldEntitiesModel"))return -1;
    uint64_t dict=rr_u64(world+RR_OFF_WEM_SECURITY_PANELS),entries=0,length=0;
    int count=-1,version=0;
    if(!u_is(dict,"Dictionary`2")||!rr_read(dict+0x20,&count,4)||count<0||count>8192||
       !rr_read(dict+0x2C,&version,4))return -1;
    if(!count)return rr_u64(world+RR_OFF_WEM_SECURITY_PANELS)==dict&&u_is(world,"WorldEntitiesModel")?0:-1;
    entries=rr_u64(dict+0x18);
    if(!PL(entries)||!rr_read(entries+0x18,&length,8)||length<(uint64_t)count||length>16384)return -1;
    float distances[RR_MAX_ALARM_BOXES];int written=0;
    for(int i=0;i<count;++i){
        unsigned char entry[24];int32_t id,next;uint64_t panel;
        if(!rr_read(entries+0x20+(uint64_t)i*24,entry,sizeof(entry)))return -1;
        memcpy(&next,entry+4,4);memcpy(&id,entry+8,4);memcpy(&panel,entry+16,8);
        if(next < -1||id<0||!u_is(panel,"SecurityPanelModel"))continue;
        uint64_t desc=rr_u64(panel+RR_OFF_ALARM_PANEL_DESC);RR_ALARM_BOX box={0};box.hacked=-1;
        if(!u_is(desc,"LocationPanelDescription")||!rr_read(desc+RR_OFF_ALARM_DESC_ID,&box.id,4)||box.id!=id||
           !rr_read(desc+RR_OFF_ALARM_DESC_POS,&box.pos,sizeof(box.pos))||!rr_camera_point_valid(box.pos))continue;
        uint64_t flag=rr_u64(panel+RR_OFF_ALARM_PANEL_HACKED);unsigned char hacked=255;
        if(u_is(flag,"BoolData")&&rr_read(flag+0x18,&hacked,1)&&hacked<=1)box.hacked=hacked;
        if(rr_u64(panel+RR_OFF_ALARM_PANEL_DESC)!=desc||!u_is(panel,"SecurityPanelModel"))continue;
        RR_V3 delta={box.pos.x-origin.x,box.pos.y-origin.y,box.pos.z-origin.z};
        float distance=rr_camera_dot(delta,delta);if(!isfinite(distance))continue;
        int at=written;
        if(written==capacity){
            at=0;for(int j=1;j<written;++j)if(distances[j]>distances[at])at=j;
            if(distance>=distances[at])continue;
        }else ++written;
        out[at]=box;distances[at]=distance;
    }
    if(rr_u64(world+RR_OFF_WEM_SECURITY_PANELS)!=dict||rr_u64(dict+0x18)!=entries||
       rr_i32(dict+0x20)!=count||rr_i32(dict+0x2C)!=version||!u_is(world,"WorldEntitiesModel"))return -1;
    return written;
}
#endif
