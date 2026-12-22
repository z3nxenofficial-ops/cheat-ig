#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include "rr_freecam_targets.h"
#include "rr_freecam_getters.h"
#include "rr_freecam_target_gate_blob.h"
#include "rr_silent.h"
#include "rr_mem.h"
#include "rr_unity.h"
static SRWLOCK target_lock=SRWLOCK_INIT;
static struct {uint32_t pid,seq,drain_frame;uint64_t remote,slot,original,klass,frame_pointer;int installed,draining;} target;
static int target_publish(const RR_FC_SOURCE* source,uint32_t frame){
    RR_FCT_REMOTE value={0};value.seq=(target.seq+2)&~1u;value.armed=1;
    value.models[0]=source->targets[0];value.models[1]=source->targets[1];
    value.frame_pointer=source->input.frame_pointer;value.frame=frame;value.controller=GetCurrentProcessId();
    uint32_t odd=value.seq|1,even=value.seq;
    int ok=rr_write(target.remote+32,&odd,4)&&rr_write(target.remote+36,(char*)&value+36,36)&&rr_write(target.remote+32,&even,4);
    target.seq=value.seq;return ok;
}
static int target_restore(void){
    if(!target.remote||target.pid!=g_rr_pid){memset(&target,0,sizeof(target));return RR_SILENT_OFF;}
    if(!target.installed)return RR_SILENT_OFF;
    uint64_t current=0;if(!rr_read(target.slot,&current,8))return RR_SILENT_RESTORE_FAILED;
    if(current==target.original){target.installed=target.draining=0;return RR_SILENT_OFF;}
    if(current!=target.remote+RR_FCT_CODE){target.installed=0;return RR_SILENT_RESTORE_FAILED;}
    uint32_t frame=0;if(!rr_read(target.frame_pointer,&frame,4))return RR_SILENT_RESTORE_FAILED;
    if(!target.draining){
        target.drain_frame=frame;target.draining=1;
        /* Keep the no-target result live through the camera's return frames. */
        if(!rr_write(target.remote+64,&frame,4))return RR_SILENT_RESTORE_FAILED;
    }
    DWORD begin=GetTickCount();
    while((uint32_t)(frame-target.drain_frame)<2&&GetTickCount()-begin<100){
        Sleep(1);if(!rr_read(target.frame_pointer,&frame,4))return RR_SILENT_RESTORE_FAILED;
    }
    if((uint32_t)(frame-target.drain_frame)<2)return RR_SILENT_READY; /* paused scene; watchdog remains resident */
    if(!rr_write(target.slot,&target.original,8)||rr_u64(target.slot)!=target.original)return RR_SILENT_RESTORE_FAILED;
    target.installed=target.draining=0;uint32_t zero=0;rr_write(target.remote+36,&zero,4);return RR_SILENT_OFF;
}
static int target_owner_alive(uint32_t pid){
    if(!pid||pid==GetCurrentProcessId())return 0;HANDLE p=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!p)return GetLastError()==ERROR_ACCESS_DENIED;int live=WaitForSingleObject(p,0)==WAIT_TIMEOUT;CloseHandle(p);return live;
}
static int target_install(const RR_FC_SOURCE* source){
    if(target.pid&&target.pid!=g_rr_pid)memset(&target,0,sizeof(target));
    if(target.installed&&target.klass==source->target_klass&&rr_u64(target.slot)==target.remote+RR_FCT_CODE){
        target.draining=0;target.frame_pointer=source->input.frame_pointer;return RR_SILENT_READY;}
    if(target.installed){int restore=target_restore();if(restore!=RR_SILENT_OFF)return restore==RR_SILENT_READY?RR_SILENT_UNAVAILABLE:restore;}
    if(!u_is(source->targets[0],"TargetSubsystemFilters")||!u_is(source->targets[1],"TargetSubsystemFilters")||
       u_klass(source->targets[0])!=source->target_klass||u_klass(source->targets[1])!=source->target_klass)return RR_SILENT_UNAVAILABLE;
    uint64_t module=0;uint32_t size=0;unsigned char actual[sizeof(rr_fc_target_signature)];
    if(!rr_module("GameAssembly.dll",&module,&size)||size<sizeof(actual)||RR_FC_TARGET_RVA>size-sizeof(actual)||
       !rr_read(module+RR_FC_TARGET_RVA,actual,sizeof(actual))||memcmp(actual,rr_fc_target_signature,sizeof(actual)))return RR_SILENT_UNAVAILABLE;
    uint64_t original=module+RR_FC_TARGET_RVA,slot=source->target_klass+RR_FC_TARGET_VTABLE,current=0,method=rr_u64(slot+8);
    char name[40]={0};RR_REGION region;
    if(!PL(method)||rr_u64(method)!=original||rr_u64(method+0x20)!=source->target_klass||
       !rr_read(rr_u64(method+0x18),name,sizeof(name)-1)||strcmp(name,"TryFindTarget")||!rr_read(slot,&current,8)||
       !rr_query_region(slot,&region)||region.state!=MEM_COMMIT||slot<region.base||slot-region.base>region.size||
       16>region.size-(slot-region.base)||(region.protect&PAGE_GUARD))return RR_SILENT_UNAVAILABLE;
    unsigned protection=region.protect&255;
    if(protection!=PAGE_READWRITE&&protection!=PAGE_WRITECOPY&&protection!=PAGE_EXECUTE_READWRITE&&protection!=PAGE_EXECUTE_WRITECOPY)return RR_SILENT_UNAVAILABLE;
    uint64_t remote=target.remote;int prepared=remote&&target.slot==slot;
    if(current!=original){
        remote=current-RR_FCT_CODE;RR_FCT_REMOTE old;unsigned char expected[sizeof(rr_freecam_target_gate_code)],check[sizeof(expected)];
        if(!PL(remote)||!rr_read(remote,&old,sizeof(old))||old.magic!=RR_FCT_MAGIC||old.version!=RR_FCT_ABI||old.size!=sizeof(old)||
           old.original!=original||old.slot!=slot||old.klass!=source->target_klass||target_owner_alive(old.controller))return RR_SILENT_IN_USE;
        memcpy(expected,rr_freecam_target_gate_code,sizeof(expected));memcpy(expected+RR_FREECAM_TARGET_GATE_CONTEXT_OFFSET,&remote,8);
        if(!rr_read(current,check,sizeof(check))||memcmp(expected,check,sizeof(check)))return RR_SILENT_IN_USE;
        target.seq=old.seq;prepared=1;
    }
    if(!prepared){
        if(!rr_drv_alloc_remote(g_rr_pid,0x2000,PAGE_EXECUTE_READWRITE,&remote))return RR_SILENT_UNAVAILABLE;
        RR_FCT_REMOTE value={0};value.magic=RR_FCT_MAGIC;value.version=RR_FCT_ABI;value.size=sizeof(value);value.original=original;value.slot=slot;value.klass=source->target_klass;
        unsigned char code[sizeof(rr_freecam_target_gate_code)],verify[sizeof(code)];memcpy(code,rr_freecam_target_gate_code,sizeof(code));
        memcpy(code+RR_FREECAM_TARGET_GATE_CONTEXT_OFFSET,&remote,8);
        if(!rr_write(remote,&value,sizeof(value))||!rr_write(remote+RR_FCT_CODE,code,sizeof(code))||
           !rr_read(remote+RR_FCT_CODE,verify,sizeof(verify))||memcmp(code,verify,sizeof(code)))return RR_SILENT_UNAVAILABLE;
        HANDLE p=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,g_rr_pid);if(!p)return RR_SILENT_UNAVAILABLE;
        int flushed=FlushInstructionCache(p,(void*)(uintptr_t)(remote+RR_FCT_CODE),sizeof(code));CloseHandle(p);if(!flushed)return RR_SILENT_UNAVAILABLE;
        target.seq=0;
    }
    target.remote=remote;target.slot=slot;target.original=original;target.klass=source->target_klass;target.pid=g_rr_pid;
    target.frame_pointer=source->input.frame_pointer;target.draining=0;
    if(!target_publish(source,source->input.frame))return RR_SILENT_UNAVAILABLE;
    if(!rr_read(slot,&current,8)||(current!=original&&current!=remote+RR_FCT_CODE))return RR_SILENT_IN_USE;
    uint64_t entry=remote+RR_FCT_CODE;target.installed=1;
    if(!rr_write(slot,&entry,8)||rr_u64(slot)!=entry){target_restore();return RR_SILENT_UNAVAILABLE;}return RR_SILENT_READY;
}
int rr_fc_targets_update(const RR_FC_SOURCE* source){
    if(!source||source->input.pid!=g_rr_pid||!PL(source->input.frame_pointer)||!PL(source->target_klass))return RR_SILENT_UNAVAILABLE;
    AcquireSRWLockExclusive(&target_lock);int status=target_install(source);
    if(status==RR_SILENT_READY&&!target_publish(source,source->input.frame))status=RR_SILENT_UNAVAILABLE;
    ReleaseSRWLockExclusive(&target_lock);return status;
}
int rr_fc_targets_disable(void){AcquireSRWLockExclusive(&target_lock);int result=target_restore();ReleaseSRWLockExclusive(&target_lock);return result;}
