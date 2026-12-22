/* A reversible IUpdater method slot; no weapon assets or code bytes change.
 * Resident gate memory remains valid for in-flight calls after restoration. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include "rr_norecoil.h"
#include "rr_norecoil_types.h"
#include "rr_norecoil_gate_blob.h"
#include "rr_mem.h"
#include "rr_unity.h"
static SRWLOCK nr_lock=SRWLOCK_INIT;
static volatile LONG nr_stopped;
static int nr_error;
static struct {uint32_t pid;uint64_t remote,slot,original,klass;int installed,prepared;RR_NR_SOURCE source;} nr_hook;
static int nr_restore(void){
    if(nr_hook.pid!=g_rr_pid){memset(&nr_hook,0,sizeof(nr_hook));return 1;}
    if(!nr_hook.installed)return 1;
    uint32_t zero=0;
    /* Disable first. Even an in-flight gate then falls through to the game. */
    if(!rr_write(nr_hook.remote+60,&zero,4))return 0;
    uint64_t current=0;if(!rr_read(nr_hook.slot,&current,8))return 0;
    if(current==nr_hook.remote+RR_NR_CODE){
        if(!rr_write(nr_hook.slot,&nr_hook.original,8)||rr_u64(nr_hook.slot)!=nr_hook.original)return 0;
    }else if(current!=nr_hook.original)return 0;
    nr_hook.installed=0;return 1;
}
static int nr_slot(const RR_NR_SOURCE* s,uint64_t original,uint64_t* slot,uint64_t* current){
    unsigned char klass[0x400];int found=0;
    if(!u_is(s->updater,"SpriteRecoilModelUpdater")||u_klass(s->updater)!=s->klass||
       !u_is(s->recoil,"RecoilModel")||u_klass(s->recoil)!=s->recoil_class||
       rr_u64(s->updater+0x30)!=s->recoil||rr_u64(s->owner_slot)!=s->recoil||
       rr_u64(s->world_slot)!=s->world||!rr_read(s->klass,klass,sizeof(klass)))return 0;
    for(int off=0x100;off+16<=sizeof(klass);off+=8){
        uint64_t pointer,info;memcpy(&pointer,klass+off,8);memcpy(&info,klass+off+8,8);
        if(!PL(pointer)||!PL(info)||rr_u64(info)!=original)continue;
        char name[32]={0};uint64_t address=rr_u64(info+0x18);
        if(!PL(address)||!rr_read(address,name,sizeof(name)-1)||strcmp(name,"Update"))continue;
        if(++found!=1)return 0;*slot=s->klass+off;*current=pointer;
    }
    RR_REGION region;
    if(found!=1||!rr_query_region(*slot,&region)||region.state!=MEM_COMMIT||region.protect&PAGE_GUARD||
       *slot<region.base||*slot-region.base>region.size||16>region.size-(*slot-region.base))return 0;
    unsigned p=region.protect&255;
    return p==PAGE_READWRITE||p==PAGE_WRITECOPY||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;
}
static int nr_alive(uint32_t pid){
    if(!pid||pid==GetCurrentProcessId())return 0;
    HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!process)return GetLastError()==ERROR_ACCESS_DENIED;
    int result=WaitForSingleObject(process,0)==WAIT_TIMEOUT;CloseHandle(process);return result;
}
static int nr_install(const RR_NR_SOURCE* s){
    if(nr_hook.pid&&nr_hook.pid!=s->pid)memset(&nr_hook,0,sizeof(nr_hook));
    if(nr_hook.installed&&nr_hook.klass==s->klass&&rr_u64(nr_hook.slot)==nr_hook.remote+RR_NR_CODE)return 1;
    uint64_t module=0;uint32_t size=0;unsigned char actual[sizeof(rr_nr_update_prefix)];
    if(!rr_module("GameAssembly.dll",&module,&size)||size<RR_NR_UPDATE_RVA+sizeof(actual)||
       !rr_read(module+RR_NR_UPDATE_RVA,actual,sizeof(actual))||memcmp(actual,rr_nr_update_prefix,sizeof(actual))){nr_error=10;return 2;}
    uint64_t original=module+RR_NR_UPDATE_RVA,slot=0,current=0;
    if(!nr_slot(s,original,&slot,&current)){nr_error=20;return 2;}
    if(nr_hook.installed&&nr_hook.slot!=slot&&!nr_restore())return 4;
    if(current!=original&&current!=nr_hook.remote+RR_NR_CODE){
        uint64_t remote=current-RR_NR_CODE;RR_NR_REMOTE old;
        unsigned char code[sizeof(rr_norecoil_gate_code)],verify[sizeof(code)];memcpy(code,rr_norecoil_gate_code,sizeof(code));
        memcpy(code+RR_NORECOIL_GATE_CONTEXT_OFFSET,&remote,8);
        if(!PL(remote)||!rr_read(remote,&old,sizeof(old))||old.magic!=RR_NR_MAGIC||old.version!=1||old.size!=sizeof(old)||
           old.original!=original||old.slot!=slot||nr_alive(old.controller)||!rr_read(current,verify,sizeof(verify))||memcmp(code,verify,sizeof(code)))return 3;
        nr_hook.remote=remote;nr_hook.slot=slot;nr_hook.pid=s->pid;nr_hook.prepared=1;
    }
    if(!nr_hook.remote||nr_hook.slot!=slot){
        uint64_t remote=0;if(!rr_drv_alloc_remote(s->pid,0x2000,PAGE_EXECUTE_READWRITE,&remote)){nr_error=30;return 2;}
        nr_hook.remote=remote;nr_hook.prepared=nr_hook.installed=0;
    }
    nr_hook.pid=s->pid;nr_hook.slot=slot;nr_hook.original=original;nr_hook.klass=s->klass;
    if(!nr_hook.prepared){
        RR_NR_REMOTE value={0};value.magic=RR_NR_MAGIC;value.version=1;value.size=sizeof(value);value.original=original;value.slot=slot;
        unsigned char code[sizeof(rr_norecoil_gate_code)],verify[sizeof(code)];memcpy(code,rr_norecoil_gate_code,sizeof(code));
        memcpy(code+RR_NORECOIL_GATE_CONTEXT_OFFSET,&nr_hook.remote,8);
        HANDLE process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,s->pid);if(!process){nr_error=40;return 2;}
        int ok=rr_write(nr_hook.remote,&value,sizeof(value))&&rr_write(nr_hook.remote+RR_NR_CODE,code,sizeof(code))&&
            rr_read(nr_hook.remote+RR_NR_CODE,verify,sizeof(verify))&&!memcmp(code,verify,sizeof(code))&&
            FlushInstructionCache(process,(void*)(uintptr_t)(nr_hook.remote+RR_NR_CODE),sizeof(code));
        CloseHandle(process);if(!ok){nr_error=50;return 2;}nr_hook.prepared=1;
    }
    return 1;
}
int rr_norecoil_update(const RR_NR_SOURCE* s){
    if(InterlockedCompareExchange(&nr_stopped,0,0))return 0;
    AcquireSRWLockExclusive(&nr_lock);int status=2;nr_error=0;
    if(InterlockedCompareExchange(&nr_stopped,0,0)){ReleaseSRWLockExclusive(&nr_lock);return 0;}
    if(s&&s->pid==g_rr_pid&&PL(s->updater)&&PL(s->frame_pointer)&&PL(s->owner_slot)&&PL(s->world_slot)){
        status=nr_install(s);
        if(status==1){
            RR_NR_SOURCE identity=*s;identity.frame=0;
            if(nr_hook.installed&&!memcmp(&identity,&nr_hook.source,sizeof(identity))){
                if(!rr_write(nr_hook.remote+56,&s->frame,4))status=nr_restore()?2:4;
                ReleaseSRWLockExclusive(&nr_lock);return status;
            }
            if(nr_hook.installed&&!nr_restore()){ReleaseSRWLockExclusive(&nr_lock);return 4;}
            uint32_t zero=0,one=1,controller=GetCurrentProcessId();uint64_t pointers[]={s->recoil,s->recoil_class,s->frame_pointer};
            uint64_t owners[]={s->owner_slot,s->world_slot,s->world};
            int ok=rr_write(nr_hook.remote+60,&zero,4)&&rr_write(nr_hook.remote+32,pointers,sizeof(pointers))&&
                rr_write(nr_hook.remote+56,&s->frame,4)&&rr_write(nr_hook.remote+68,&controller,4)&&
                rr_write(nr_hook.remote+72,owners,sizeof(owners))&&rr_write(nr_hook.remote+60,&one,4);
            uint64_t entry=nr_hook.remote+RR_NR_CODE;
            if(ok&&!nr_hook.installed){nr_hook.installed=1;ok=rr_write(nr_hook.slot,&entry,8)&&rr_u64(nr_hook.slot)==entry;}
            if(ok)nr_hook.source=identity;
            if(!ok)status=nr_restore()?2:4;
        }
    }
    if(status!=1&&nr_hook.installed&&!nr_restore())status=4;
    ReleaseSRWLockExclusive(&nr_lock);return status;
}
int rr_norecoil_disable(void){AcquireSRWLockExclusive(&nr_lock);int ok=nr_restore();ReleaseSRWLockExclusive(&nr_lock);return ok?0:4;}
void rr_norecoil_stop(void){InterlockedExchange(&nr_stopped,1);rr_norecoil_disable();}
uint32_t rr_norecoil_count(void){uint32_t value=0;AcquireSRWLockShared(&nr_lock);if(nr_hook.pid==g_rr_pid&&nr_hook.remote)rr_read(nr_hook.remote+64,&value,4);ReleaseSRWLockShared(&nr_lock);return value;}
int rr_norecoil_error(void){return nr_error;}
