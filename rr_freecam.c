/* Override one scene-owned virtual camera's pure state getter. The game still
   applies that state to its output camera through its normal render pipeline. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "rr_freecam.h"
#include "rr_freecam_types.h"
#include "rr_freecam_targets.h"
#include "rr_freecam_gate_blob.h"
#include "rr_freecam_getters.h"
#include "rr_silent.h"
#include "rr_mem.h"
#include "rr_unity.h"
static SRWLOCK lock=SRWLOCK_INIT;
static volatile LONG stopped;
static struct {uint32_t pid,seq,offset,nslots;uint64_t remote,slot,original,klass,slots[4];int installed,prepared;} hook;
static int writable(uint64_t address,size_t bytes){
    RR_REGION r;if(!rr_query_region(address,&r)||r.state!=MEM_COMMIT||address<r.base||
        address-r.base>r.size||bytes>r.size-(address-r.base)||(r.protect&PAGE_GUARD))return 0;
    unsigned p=r.protect&255;return p==PAGE_READWRITE||p==PAGE_WRITECOPY||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;
}
static int publish(const RR_FC_SOURCE* source,RR_V3 position,RR_Q4 rotation){
    if(!hook.remote||hook.pid!=g_rr_pid)return 0;
    RR_FC_REMOTE value={0};value.seq=(hook.seq+2)&~1u;value.active=source!=NULL;
    if(source){value.model=source->model;value.frame_pointer=source->input.frame_pointer;value.frame=source->input.frame;}
    value.controller=GetCurrentProcessId();memcpy(value.position,&position,sizeof(position));memcpy(value.rotation,&rotation,sizeof(rotation));value.state_offset=hook.offset;
    uint32_t even=value.seq,odd=even|1;
    int ok=rr_write(hook.remote+32,&odd,4)&&rr_write(hook.remote+36,(char*)&value+36,60)&&rr_write(hook.remote+32,&even,4);
    hook.seq=value.seq;return ok;
}
static int restore(void){
    if(!hook.remote||hook.pid!=g_rr_pid){memset(&hook,0,sizeof(hook));return 1;}
    if(!hook.installed)return 1;
    if(!publish(NULL,(RR_V3){0},(RR_Q4){0}))return 0;
    int ok=1,still_owned=0;
    for(unsigned i=0;i<hook.nslots;++i){uint64_t current=0;
        if(!rr_read(hook.slots[i],&current,8)){ok=0;still_owned=1;continue;}
        if(current==hook.remote+RR_FC_CODE){
            if(!rr_write(hook.slots[i],&hook.original,8)||rr_u64(hook.slots[i])!=hook.original){ok=0;still_owned=1;}
        }else if(current!=hook.original)ok=0;
    }
    hook.installed=still_owned;return ok;
}
static int alive(uint32_t pid){
    if(!pid||pid==GetCurrentProcessId())return 0;HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!process)return GetLastError()==ERROR_ACCESS_DENIED;int live=WaitForSingleObject(process,0)==WAIT_TIMEOUT;CloseHandle(process);return live;
}
static int install(const RR_FC_SOURCE* source){
    if(hook.pid&&hook.pid!=source->input.pid)memset(&hook,0,sizeof(hook));
    if(hook.installed&&hook.klass==source->klass){
        int all=1;for(unsigned i=0;i<hook.nslots;++i)if(rr_u64(hook.slots[i])!=hook.remote+RR_FC_CODE)all=0;
        if(all)return RR_SILENT_READY;
    }
    char name[96];if(!u_class_name(source->klass,name,sizeof(name))||u_klass(source->model)!=source->klass)return RR_SILENT_UNAVAILABLE;
    unsigned which=0;for(;which<sizeof(rr_fc_getters)/sizeof(rr_fc_getters[0]);++which)if(!strcmp(name,rr_fc_getters[which].name))break;
    if(which==sizeof(rr_fc_getters)/sizeof(rr_fc_getters[0]))return RR_SILENT_UNAVAILABLE;
    uint64_t module=0;uint32_t size=0;unsigned char body[148];
    if(!rr_module("GameAssembly.dll",&module,&size)||rr_fc_getters[which].rva>size-sizeof(body)||
       !rr_read(module+rr_fc_getters[which].rva,body,sizeof(body))||memcmp(body,rr_fc_getters[which].body,sizeof(body)))return RR_SILENT_UNAVAILABLE;
    uint64_t original=module+rr_fc_getters[which].rva,slots[4]={0},current[4]={0};unsigned nslots=0;unsigned char klass[0x600];
    if(!rr_read(source->klass,klass,sizeof(klass)))return RR_SILENT_UNAVAILABLE;
    for(int at=0x100;at+16<=sizeof(klass);at+=8){
        uint64_t pointer,method;memcpy(&pointer,klass+at,8);memcpy(&method,klass+at+8,8);
        if(!PL(pointer)||!PL(method)||rr_u64(method)!=original)continue;
        char method_name[32]={0};if(!rr_read(rr_u64(method+0x18),method_name,sizeof(method_name)-1)||strcmp(method_name,"get_State"))continue;
        if(rr_u64(method+0x20)!=source->klass||nslots==4||!writable(source->klass+at,16))return RR_SILENT_UNAVAILABLE;
        slots[nslots]=source->klass+at;current[nslots++]=pointer;
    }
    if(!nslots)return RR_SILENT_UNAVAILABLE;
    if(hook.installed&&!restore())return RR_SILENT_RESTORE_FAILED;
    for(unsigned i=0;i<nslots;++i)if(!rr_read(slots[i],&current[i],8))return RR_SILENT_UNAVAILABLE;
    uint64_t foreign=0;for(unsigned i=0;i<nslots;++i)if(current[i]!=original){foreign=current[i];break;}
    if(foreign){
        uint64_t remote=foreign-RR_FC_CODE;RR_FC_REMOTE old;unsigned char code[sizeof(rr_freecam_gate_code)],verify[sizeof(code)];
        if(!PL(remote)||!rr_read(remote,&old,sizeof(old))||old.magic!=RR_FC_MAGIC||old.version!=RR_FC_ABI||old.size!=sizeof(old)||
            old.slot!=slots[0]||old.nslots!=nslots||memcmp(old.slots,slots,nslots*8)||old.original!=original||alive(old.controller))return RR_SILENT_IN_USE;
        for(unsigned i=0;i<nslots;++i)if(current[i]!=original&&current[i]!=foreign)return RR_SILENT_IN_USE;
        memcpy(code,rr_freecam_gate_code,sizeof(code));memcpy(code+RR_FREECAM_GATE_CONTEXT_OFFSET,&remote,8);
        if(!rr_read(foreign,verify,sizeof(verify))||memcmp(code,verify,sizeof(code)))return RR_SILENT_IN_USE;
        hook.remote=remote;hook.seq=old.seq;hook.prepared=1;
    }else if(!hook.remote||hook.nslots!=nslots||memcmp(hook.slots,slots,nslots*8)){
        uint64_t remote=0;if(!rr_drv_alloc_remote(source->input.pid,0x2000,PAGE_EXECUTE_READWRITE,&remote))return RR_SILENT_UNAVAILABLE;
        hook.remote=remote;hook.prepared=0;hook.seq=0;
    }
    hook.pid=source->input.pid;hook.slot=slots[0];hook.nslots=nslots;memcpy(hook.slots,slots,nslots*8);
    hook.original=original;hook.klass=source->klass;hook.offset=rr_fc_getters[which].offset;
    if(!hook.prepared){
        RR_FC_REMOTE state={0};state.magic=RR_FC_MAGIC;state.version=RR_FC_ABI;state.size=sizeof(state);state.original=original;state.slot=slots[0];
        state.nslots=nslots;memcpy(state.slots,slots,nslots*8);
        state.controller=GetCurrentProcessId();state.state_offset=hook.offset;
        unsigned char code[sizeof(rr_freecam_gate_code)],check[sizeof(code)];memcpy(code,rr_freecam_gate_code,sizeof(code));memcpy(code+RR_FREECAM_GATE_CONTEXT_OFFSET,&hook.remote,8);
        if(!rr_write(hook.remote,&state,sizeof(state))||!rr_write(hook.remote+RR_FC_CODE,code,sizeof(code))||
            !rr_read(hook.remote+RR_FC_CODE,check,sizeof(check))||memcmp(check,code,sizeof(code)))return RR_SILENT_UNAVAILABLE;
        HANDLE process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,hook.pid);
        if(!process)return RR_SILENT_UNAVAILABLE;int flushed=FlushInstructionCache(process,(void*)(uintptr_t)(hook.remote+RR_FC_CODE),sizeof(code));CloseHandle(process);
        if(!flushed)return RR_SILENT_UNAVAILABLE;hook.prepared=1;
    }
    if(!publish(NULL,(RR_V3){0},(RR_Q4){0}))return RR_SILENT_UNAVAILABLE;
    for(unsigned i=0;i<nslots;++i)if(!rr_read(slots[i],&current[i],8)||(current[i]!=original&&current[i]!=hook.remote+RR_FC_CODE))return RR_SILENT_IN_USE;
    uint64_t entry=hook.remote+RR_FC_CODE;hook.installed=1;
    for(unsigned i=0;i<nslots;++i)if(!rr_write(slots[i],&entry,8)||rr_u64(slots[i])!=entry)return restore()?RR_SILENT_UNAVAILABLE:RR_SILENT_RESTORE_FAILED;
    return RR_SILENT_READY;
}
int rr_freecam_update(const RR_FC_SOURCE* source,RR_V3 position,RR_Q4 rotation){
    if(InterlockedCompareExchange(&stopped,0,0))return RR_SILENT_OFF;
    AcquireSRWLockExclusive(&lock);int status=RR_SILENT_UNAVAILABLE;
    if(InterlockedCompareExchange(&stopped,0,0)){ReleaseSRWLockExclusive(&lock);return RR_SILENT_OFF;}
    float norm=rotation.x*rotation.x+rotation.y*rotation.y+rotation.z*rotation.z+rotation.w*rotation.w;
    if(source&&source->input.pid==g_rr_pid&&PL(source->model)&&PL(source->input.frame_pointer)&&
        isfinite(position.x)&&isfinite(position.y)&&isfinite(position.z)&&fabsf(position.x)<200000&&fabsf(position.y)<200000&&fabsf(position.z)<200000&&
        isfinite(norm)&&fabsf(norm-1)<.01f){
        /* Guard interaction selection before the detached pose becomes visible. */
        status=rr_fc_targets_update(source);
        if(status==RR_SILENT_READY)status=install(source);
        if(status==RR_SILENT_READY&&!publish(source,position,rotation))status=RR_SILENT_UNAVAILABLE;
    }
    if(status!=RR_SILENT_READY){if(!restore())status=RR_SILENT_RESTORE_FAILED;else rr_fc_targets_disable();}
    ReleaseSRWLockExclusive(&lock);return status;
}
int rr_freecam_disable(void){AcquireSRWLockExclusive(&lock);int ok=restore();
    int result=ok?rr_fc_targets_disable():RR_SILENT_RESTORE_FAILED;
    ReleaseSRWLockExclusive(&lock);return result;}
void rr_freecam_stop(void){InterlockedExchange(&stopped,1);rr_freecam_disable();}
