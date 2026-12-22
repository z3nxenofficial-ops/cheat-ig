/* Scene-scoped interface interception. The game code section is untouched;
   the one validated VirtualInvokeData method pointer is restored on disable.
   Gate storage stays allocated until the game exits so an in-flight call can
   always finish after restoration or controller shutdown. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <string.h>
#include "rr_silent.h"
#include "rr_silent_types.h"
#include "rr_silent_gate_blob.h"
#include "rr_silent_getter.h"
#include "rr_mem.h"
#include "rr_unity.h"
static SRWLOCK silent_lock=SRWLOCK_INIT;
static volatile LONG stopped;
static struct {uint32_t pid,seq;uint64_t remote,slot,original,klass;int installed,prepared;} hook;

int rr_silent_angles(RR_V3 origin,RR_V3 target,float* yaw,float* pitch){
    float x=target.x-origin.x,y=target.y-origin.y,z=target.z-origin.z;
    float flat=x*x+z*z,length2=flat+y*y;
    if(!yaw||!pitch||!isfinite(length2)||length2<.0001f)return 0;
    *yaw=atan2f(x,z);*pitch=atan2f(-y,sqrtf(flat));
    return isfinite(*yaw)&&isfinite(*pitch);
}
static int writable(uint64_t address,size_t bytes){
    RR_REGION region;
    if(!rr_query_region(address,&region)||region.state!=MEM_COMMIT||address<region.base||
       address-region.base>region.size||bytes>region.size-(address-region.base)||(region.protect&PAGE_GUARD))return 0;
    unsigned p=region.protect&255;
    return p==PAGE_READWRITE||p==PAGE_WRITECOPY||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;
}
static int publish(const RR_SILENT_SOURCE* source,int flags,float yaw,float pitch,const RR_INPUT_USE* use){
    if(!hook.remote||hook.pid!=g_rr_pid)return 0;
    RR_SILENT_REMOTE value={0};value.seq=(hook.seq+2u)&~1u;value.flags=flags;
    if(source){value.model=source->model;value.frame_pointer=source->frame_pointer;value.frame=source->frame;}
    value.controller=GetCurrentProcessId();value.yaw=yaw;value.pitch=pitch;
    if(use){value.use_command=use->command;value.use_id=use->id;value.use_request=use->request;
        value.armor_action=use->armor_action;value.armor_source=use->armor_source;value.armor_target=use->armor_target;
        value.armor_move=use->armor_move;value.armor_box=use->armor_box;value.armor_class=use->armor_class;value.armor_set=use->armor_set;}
    uint32_t even=value.seq,odd=even|1;
    int ok=rr_write(hook.remote+32,&odd,4)&&rr_write(hook.remote+36,(char*)&value+36,36)&&
           rr_write(hook.remote+88,(char*)&value+88,16)&&rr_write(hook.remote+112,(char*)&value+112,56)&&rr_write(hook.remote+32,&even,4);
    hook.seq=value.seq;return ok;
}
static int restore_locked(void){
    if(!hook.remote||hook.pid!=g_rr_pid){memset(&hook,0,sizeof(hook));return 1;}
    if(!hook.installed)return 1;
    publish(NULL,0,0,0,NULL);
    if(hook.installed){
        uint64_t current=0,ours=hook.remote+RR_SILENT_CODE_OFFSET;
        if(!rr_read(hook.slot,&current,8))return 0;
        if(current==ours){
            if(!rr_write(hook.slot,&hook.original,8)||rr_u64(hook.slot)!=hook.original)return 0;
        }else if(current!=hook.original){hook.installed=0;return 0;}
    }
    hook.installed=0;return 1;
}
static int controller_alive(uint32_t pid){
    if(!pid||pid==GetCurrentProcessId())return 0;
    HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!process)return GetLastError()==ERROR_ACCESS_DENIED;
    int alive=WaitForSingleObject(process,0)==WAIT_TIMEOUT;CloseHandle(process);return alive;
}
static int method_slot(const RR_SILENT_SOURCE* source,uint64_t original,uint64_t* slot,uint64_t* current){
    unsigned char klass[0x400];int found=0;
    if(!u_is(source->model,"BattleInputDataModel")||u_klass(source->model)!=source->klass||
       !rr_read(source->klass,klass,sizeof(klass)))return 0;
    for(int off=0x100;off+16<=sizeof(klass);off+=8){
        uint64_t pointer,info;memcpy(&pointer,klass+off,8);memcpy(&info,klass+off+8,8);
        if(!PL(pointer)||!PL(info)||rr_u64(info)!=original)continue;
        uint64_t name=rr_u64(info+0x18);char text[128]={0};
        if(!PL(name)||!rr_read(name,text,127)||strcmp(text,"get_InputData"))continue;
        if(++found!=1)return 0;*slot=source->klass+off;*current=pointer;
    }
    return found==1&&writable(*slot,16);
}
static int install_locked(const RR_SILENT_SOURCE* source){
    if(hook.pid&&hook.pid!=source->pid)memset(&hook,0,sizeof(hook));
    if(hook.installed&&hook.klass==source->klass&&hook.pid==source->pid&&
       rr_u64(hook.slot)==hook.remote+RR_SILENT_CODE_OFFSET)return RR_SILENT_READY;
    uint64_t module=0;uint32_t size=0;
    unsigned char actual[sizeof(rr_silent_expected_getter)];
    if(source->pid!=g_rr_pid||!rr_module("GameAssembly.dll",&module,&size)||size<RR_SILENT_GETTER_RVA+sizeof(actual)||
       !rr_read(module+RR_SILENT_GETTER_RVA,actual,sizeof(actual))||
       memcmp(actual,rr_silent_expected_getter,sizeof(actual)))return RR_SILENT_UNAVAILABLE;
    uint64_t original=module+RR_SILENT_GETTER_RVA,slot=0,current=0;
    if(!method_slot(source,original,&slot,&current))return RR_SILENT_UNAVAILABLE;
    if(hook.installed&&hook.slot==slot&&hook.pid==source->pid&&rr_u64(slot)==hook.remote+RR_SILENT_CODE_OFFSET)return RR_SILENT_READY;
    if(hook.installed&&!restore_locked())return RR_SILENT_RESTORE_FAILED;
    unsigned char code[sizeof(rr_silent_gate_code)];memcpy(code,rr_silent_gate_code,sizeof(code));
    if(current!=original){
        uint64_t remote=current-RR_SILENT_CODE_OFFSET;RR_SILENT_REMOTE old;
        if(!PL(remote)||!rr_read(remote,&old,sizeof(old))||old.magic!=RR_SILENT_MAGIC||old.version!=RR_SILENT_ABI||
           old.size!=sizeof(old)||old.original!=original||old.slot!=slot)return RR_SILENT_IN_USE;
        memcpy(code+RR_SILENT_GATE_CONTEXT_OFFSET,&remote,8);unsigned char verify[sizeof(code)];
        if(!rr_read(current,verify,sizeof(verify))||memcmp(code,verify,sizeof(code))||controller_alive(old.controller))return RR_SILENT_IN_USE;
        hook.remote=remote;hook.seq=old.seq;hook.prepared=1;
    }else{
        HANDLE process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,source->pid);
        if(!process)return RR_SILENT_UNAVAILABLE;
        if(!hook.remote||hook.slot!=slot||hook.pid!=source->pid){
            uint64_t remote=0;
            if(!rr_drv_alloc_remote(source->pid,0x2000,PAGE_EXECUTE_READWRITE,&remote)){CloseHandle(process);return RR_SILENT_UNAVAILABLE;}
            hook.remote=remote;hook.slot=slot;hook.pid=source->pid;hook.original=original;hook.klass=source->klass;
            hook.seq=0;hook.prepared=0;
        }
        if(!hook.prepared){
        uint64_t remote=hook.remote;
        RR_SILENT_REMOTE state={0};state.magic=RR_SILENT_MAGIC;state.version=RR_SILENT_ABI;state.size=sizeof(state);
        state.original=original;state.slot=slot;state.controller=GetCurrentProcessId();
        memcpy(code+RR_SILENT_GATE_CONTEXT_OFFSET,&remote,8);
        if(!rr_write(remote,&state,sizeof(state))||!rr_write(remote+RR_SILENT_CODE_OFFSET,code,sizeof(code))){CloseHandle(process);return RR_SILENT_UNAVAILABLE;}
        unsigned char verify[sizeof(code)];RR_SILENT_REMOTE copied;
        if(!rr_read(remote,&copied,sizeof(copied))||memcmp(&state,&copied,sizeof(state))||
           !rr_read(remote+RR_SILENT_CODE_OFFSET,verify,sizeof(verify))||memcmp(code,verify,sizeof(code))){CloseHandle(process);return RR_SILENT_UNAVAILABLE;}
        if(!FlushInstructionCache(process,(void*)(uintptr_t)(remote+RR_SILENT_CODE_OFFSET),sizeof(code))){CloseHandle(process);return RR_SILENT_UNAVAILABLE;}
        hook.prepared=1;
        }
        CloseHandle(process);
    }
    hook.pid=source->pid;hook.slot=slot;hook.original=original;hook.klass=source->klass;
    if(!publish(source,0,0,0,NULL))return RR_SILENT_UNAVAILABLE;
    uint64_t entry=hook.remote+RR_SILENT_CODE_OFFSET;
    if(!rr_read(slot,&current,8))return RR_SILENT_UNAVAILABLE;
    if(current!=original&&current!=entry)return RR_SILENT_IN_USE;
    /* Remember a possibly completed write even if its verification fails, so
       a transport error cannot bypass the subsequent restoration attempt. */
    hook.installed=1;
    if(!rr_write(slot,&entry,8)||rr_u64(slot)!=entry){
        return restore_locked()?RR_SILENT_UNAVAILABLE:RR_SILENT_RESTORE_FAILED;
    }
    return RR_SILENT_READY;
}
int rr_input_shot_pending(const RR_SILENT_SOURCE* source){
    unsigned char shot=0;
    /* BattleInputDataModel.InputData + BattleInputData.IsShotInput. This is
       activity for hitbox cycling; the dispatcher tests the consumed value. */
    return source&&source->pid==g_rr_pid&&PL(source->model)&&rr_read(source->model+0x18+0x2c,&shot,1)&&shot==1;
}
int rr_input_update(const RR_SILENT_SOURCE* source,int valid,int on_shot,float yaw,float pitch,const RR_INPUT_USE* use){
    if(InterlockedCompareExchange(&stopped,0,0))return RR_SILENT_OFF;
    AcquireSRWLockExclusive(&silent_lock);
    int status=RR_SILENT_UNAVAILABLE;
    if(!InterlockedCompareExchange(&stopped,0,0)&&source&&source->pid==g_rr_pid&&PL(source->model)&&PL(source->frame_pointer)){
        if(!isfinite(yaw)||!isfinite(pitch)||fabsf(yaw)>3.142f||fabsf(pitch)>1.571f)valid=0;
        status=install_locked(source);
        int flags=valid?(RR_SILENT_TARGET_VALID|(on_shot?RR_SILENT_ON_SHOT:0)):0;
        if(use&&use->freeze)flags|=RR_INPUT_FREEZE;
        if(use&&PL(use->command)&&use->id>=0&&use->request){
            if(PL(use->armor_action)&&PL(use->armor_source)&&PL(use->armor_target)&&PL(use->armor_move)&&
               PL(use->armor_box)&&PL(use->armor_class)&&PL(use->armor_set))flags|=RR_INPUT_ARMOR;
            else if(use->armor_action||use->armor_source||use->armor_target)use=NULL;
            else flags|=RR_INPUT_USE_ENTITY;
        }
        else if(!(flags&RR_INPUT_FREEZE))use=NULL;
        if(status==RR_SILENT_READY&&!publish(source,flags,yaw,pitch,use))
            status=restore_locked()?RR_SILENT_UNAVAILABLE:RR_SILENT_RESTORE_FAILED;
        if(status!=RR_SILENT_READY&&hook.installed&&!restore_locked())status=RR_SILENT_RESTORE_FAILED;
    }else if(!restore_locked())status=RR_SILENT_RESTORE_FAILED;
    ReleaseSRWLockExclusive(&silent_lock);return status;
}
int rr_silent_update(const RR_SILENT_SOURCE* source,int valid,int on_shot,float yaw,float pitch){
    return rr_input_update(source,valid,on_shot,yaw,pitch,NULL);
}
uint32_t rr_input_use_consumed(void){
    uint32_t value=0;AcquireSRWLockShared(&silent_lock);
    if(hook.installed&&hook.pid==g_rr_pid)rr_read(hook.remote+104,&value,4);
    ReleaseSRWLockShared(&silent_lock);return value;
}
int rr_silent_disable(void){
    AcquireSRWLockExclusive(&silent_lock);int ok=restore_locked();ReleaseSRWLockExclusive(&silent_lock);
    return ok?RR_SILENT_OFF:RR_SILENT_RESTORE_FAILED;
}
void rr_silent_stop(void){InterlockedExchange(&stopped,1);rr_silent_disable();}
