/* Actual Unity renderer material replacement. Every engine call runs on the
   scene Update thread. Original material arrays stay GC-rooted until restored.
   Source materials are cloned; shared game assets are never recolored. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include "rr_materials.h"
#include "rr_material_native.h"
#include "rr_material_gate_blob.h"
#include "rr_material_legacy_gate.h"
#include "rr_mem.h"
#include "rr_user_range.h"
#include "rr_unity.h"
#include "menu_bridge.h"

typedef struct {uint64_t object,native;RR_GC_HANDLE handle;uint32_t color;int power,rim,depth;int32_t instance_id;} MAT_PALETTE;
typedef struct {
    RR_MATERIAL_TARGET target;
    uint64_t original,applied;
    RR_GC_HANDLE handle;uint32_t length,seen,missed;
    int active,shadow_owned,shadow_original;int32_t applied_id;
} MAT_RENDERER;
static struct {
    uint64_t remote,slot,original,module,shader;RR_MATERIAL_SCENE scene;
    unsigned count,generation,audit_cursor,retries;int failed,fail_site,install_reason,properties[16];DWORD at,failed_at,audit_at;
    unsigned instance_offset;uint64_t player_state;
    uint64_t repaired[RR_MATERIAL_TARGETS];unsigned repaired_count;
    RR_MATERIAL_COMMAND commands[RR_MATERIAL_COMMANDS];
    MAT_PALETTE palette[BR_COLOR_COUNT];MAT_RENDERER renderers[RR_MATERIAL_TARGETS];
} mat;
/* Failure sites: 1 disable restore, 2 scene change detach, 3 palette create, 4 palette configure,
   5 stale renderer restore, 6 renderer audit. Recorded so a failure is diagnosable. */
#define FAIL(site) do{mat.failed=1;mat.fail_site=(site);mat.failed_at=GetTickCount();}while(0)
static struct {DWORD tick_ms;int fresh,captured,queued,applied,audit_changed,unseen_restored;
    int capture_submit_ok,capture_submit_fail,apply_submit_ok,apply_submit_fail,last_fail_count,stale_at_apply,native_checked,shadow_forced;} perf;
static SRWLOCK material_lock=SRWLOCK_INIT;
static volatile LONG material_stopping;
static volatile LONG material_worker_started;
static HANDLE material_worker;
static SRWLOCK material_snapshot_lock=SRWLOCK_INIT;
static RR_PLAYER material_players[RR_MAX_PLAYERS];
static int material_player_count;
static DWORD material_snapshot_at;
static const char* property_names[]={"_InnerColor","_MidColor","_OuterColor",
    "_FresnelPower","_Middle_Color_Pos","_AlphaMult","_Use_SoftParticleFactor",
    "_UseRemap","_ZTest","_ZWrite","_Cull","_Surface","_Blend","_SrcBlend","_DstBlend"};
static RR_MATERIAL_ARG literal(uint64_t value){RR_MATERIAL_ARG a={value,0,0};return a;}
static RR_MATERIAL_ARG reference(int command,int offset,int kind){
    RR_MATERIAL_ARG a={mat.remote+48+(uint64_t)command*sizeof(RR_MATERIAL_COMMAND)+72,offset,kind};return a;
}
static int command(int function,RR_MATERIAL_ARG a,RR_MATERIAL_ARG b,RR_MATERIAL_ARG c,RR_MATERIAL_ARG d){
    if(mat.count>=RR_MATERIAL_COMMANDS)return -1;
    int i=(int)mat.count++;RR_MATERIAL_COMMAND* q=&mat.commands[i];memset(q,0,sizeof(*q));
    q->function=function<0?0:mat.module+rr_mat_functions[function].rva;q->arg[0]=a;q->arg[1]=b;q->arg[2]=c;q->arg[3]=d;
    if(function==RR_MAT_FN_GET_MATERIALS||function==RR_MAT_FN_SET_MATERIALS||function==RR_MAT_FN_INSTANTIATE||
       function==RR_MAT_FN_DESTROY||function==RR_MAT_FN_GET_NAME||function==RR_MAT_FN_LOAD_ALL||
       function==RR_MAT_FN_REQUEST_DONE||function==RR_MAT_FN_REQUEST_ASSETS||function==RR_MAT_FN_SET_SHADOW){
        q->receiver_native=a.kind==0&&rr_user_range(a.value,0x18)?rr_u64(a.value+0x10):0;
        if(!rr_user_range(q->receiver_native,1)){q->function=0;memset(q->arg,0,sizeof(q->arg));}
    }
    return i;
}
#define A(x) literal((uint64_t)(x))
#define Z A(0)
static int submit(void){
    if(!mat.count)return 1;
    uint32_t pending=rr_u32(mat.remote+32);if(pending)return 0;
    uint32_t state[4]={0,0,mat.count,0};
    if(!rr_write(mat.remote+48,mat.commands,mat.count*sizeof(mat.commands[0]))||
       !rr_write(mat.remote+32,state,sizeof(state)))return 0;
    pending=1;if(!rr_write(mat.remote+32,&pending,4))return 0;
    DWORD start=GetTickCount();
    do{
        if(!rr_read(mat.remote+32,&pending,4))return 0;
        if(!pending)break;Sleep(1);
    }while(GetTickCount()-start<1500);
    if(pending||rr_u32(mat.remote+44)||!rr_u32(mat.remote+36))return 0;
    if(!rr_read(mat.remote+48,mat.commands,mat.count*sizeof(mat.commands[0])))return 0;
    for(unsigned i=0;i<mat.count;++i)if(!mat.commands[i].status)return 0;
    return 1;
}
static int renderer_live(const MAT_RENDERER* p){
    return u_klass(p->target.renderer)==p->target.klass&&rr_u64(p->target.renderer+0x10)==p->target.native;
}
static uint64_t material_source(uint64_t array){
    uint64_t count=rr_u64(array+0x18);if(count>32)return 0;
    for(unsigned i=0;i<count;++i){uint64_t item=rr_u64(array+0x20+i*8);if(u_is(item,"Material"))return item;}
    return 0;
}
static int detach(void){
    if(!mat.remote)return 1;
    uint32_t pending=rr_u32(mat.remote+32);if(pending==2)return 0;
    if(pending==1){uint32_t zero=0;if(!rr_write(mat.remote+32,&zero,4))return 0;}
    if(rr_u64(mat.slot)==mat.remote+0x10000&&!rr_write(mat.slot,&mat.original,8))return 0;
    DWORD began=GetTickCount();while(rr_u32(mat.remote+0x3F00)){if(GetTickCount()-began>1500)return 0;Sleep(1);}
    mat.remote=mat.slot=mat.original=0;return 1;
}
/* A tool instance that was killed leaves its dispatcher in the game's class slot, which blocks every
   later install. Restore the original method only when the slot holds a byte-exact copy of our gate
   and the gate is idle; anything else is left alone. */
static int recover_stale_gate(uint64_t slot,uint64_t original,uint64_t current_owner){
    uint64_t entry=rr_u64(slot);
    if(entry==original||entry<0x10000||!rr_user_range(entry,sizeof(rr_material_gate_code)))return 0;
    uint64_t remote=entry-0x10000;if(!rr_user_range(remote,0x20000))return 0;
    unsigned char code[sizeof(rr_material_gate_code)],expected[sizeof(rr_material_gate_code)];
    if(!rr_read(entry,code,sizeof(code)))return 0;
    memcpy(expected,rr_material_gate_code,sizeof(expected));memcpy(expected+RR_MATERIAL_GATE_CONTEXT_OFFSET,&remote,8);
    int matching=!memcmp(code,expected,sizeof(code));
    if(!matching){
        unsigned char prior[sizeof(rr_material_legacy_gate_code)],prior_expected[sizeof(rr_material_legacy_gate_code)];
        memcpy(prior_expected,rr_material_legacy_gate_code,sizeof(prior_expected));
        memcpy(prior_expected+RR_MATERIAL_LEGACY_GATE_CONTEXT_OFFSET,&remote,8);
        matching=rr_read(entry,prior,sizeof(prior))&&!memcmp(prior,prior_expected,sizeof(prior));
    }
    if(!matching||rr_u64(remote)!=original||rr_u32(remote+0x3F00))return 0;
    uint32_t pending=rr_u32(remote+32);
    if(pending){if(pending!=1||rr_u64(remote+8)==current_owner)return 0;uint32_t zero=0;if(!rr_write(remote+32,&zero,4))return 0;}
    if(!rr_write(slot,&original,8))return 0;
    DWORD began=GetTickCount();while(rr_u32(remote+0x3F00)){if(GetTickCount()-began>1500)return 0;Sleep(1);}
    return rr_u64(slot)==original;
}
static int install(const RR_MATERIAL_SCENE* scene){
    mat.install_reason=1;
    if(!u_is(scene->owner,"BattleUpdater")||rr_u64(scene->world_slot)!=scene->world)return 0;
    mat.install_reason=2;uint32_t size=0;if(!rr_module("GameAssembly.dll",&mat.module,&size))return 0;
    unsigned char bytes[64];
    for(unsigned i=0;i<sizeof(rr_mat_functions)/sizeof(rr_mat_functions[0]);++i){
        mat.install_reason=100+(int)i;
        if(rr_mat_functions[i].rva+sizeof(bytes)>size||!rr_read(mat.module+rr_mat_functions[i].rva,bytes,sizeof(bytes))||
           memcmp(bytes,rr_mat_functions[i].body,sizeof(bytes)))return 0;
    }
    uint64_t unity=0;uint32_t unity_size=0;
    mat.install_reason=150;
    if(!rr_module("UnityPlayer.dll",&unity,&unity_size)||unity_size<0x90100||
       !rr_read(unity+0x90080,bytes,sizeof(rr_mat_unity_material_body))||memcmp(bytes,rr_mat_unity_material_body,sizeof(rr_mat_unity_material_body))||
       !rr_read(unity+0x8EBA0,bytes,sizeof(rr_mat_unity_shadow_body))||memcmp(bytes,rr_mat_unity_shadow_body,sizeof(rr_mat_unity_shadow_body)))return 0;
    uint64_t object_class=rr_u64(mat.module+RR_MAT_OBJECT_CLASS_RVA),statics=rr_u64(object_class+0xB8);
    if(!rr_user_range(statics,4)||!rr_read(statics,&mat.instance_offset,4)||mat.instance_offset!=8)return 0;
    uint64_t klass=u_klass(scene->owner),original=mat.module+rr_mat_functions[RR_MAT_FN_UPDATE].rva,slot=0;
    mat.install_reason=3;
    for(unsigned off=0x138;off<0x900;off+=16){
        uint64_t info=rr_u64(klass+off+8);char name[32]={0};
        if(!rr_user_range(info,0x28)||rr_u64(info)!=original||rr_u64(info+0x20)!=klass)continue;
        uint64_t name_ptr=rr_u64(info+0x18);
        if(!rr_user_range(name_ptr,sizeof(name)-1)||!rr_read(name_ptr,name,sizeof(name)-1)||strcmp(name,"Update"))continue;
        if(slot){mat.install_reason=4;return 0;}slot=klass+off;
    }
    if(!slot||!rr_user_range(slot,8))return 0;
    if(rr_u64(slot)!=original&&!recover_stale_gate(slot,original,scene->owner)){mat.install_reason=9;return 0;}
    if(rr_u64(slot)!=original)return 0;
    mat.install_reason=5;uint64_t remote=0;if(!rr_drv_alloc_remote(scene->pid,0x20000,PAGE_EXECUTE_READWRITE,&remote))return 0;
    unsigned char code[sizeof(rr_material_gate_code)];memcpy(code,rr_material_gate_code,sizeof(code));
    memcpy(code+RR_MATERIAL_GATE_CONTEXT_OFFSET,&remote,8);
    RR_MATERIAL_REMOTE context={0};context.original=original;context.owner=scene->owner;context.world_slot=scene->world_slot;context.world=scene->world;
    context.main_thread_function=mat.module+rr_mat_functions[RR_MAT_FN_MAIN_THREAD].rva;
    uint32_t idle=0;
    mat.install_reason=6;
    if(!rr_user_range(remote,0x20000)||!rr_write(remote,&context,sizeof(context))||!rr_write(remote+0x3F00,&idle,4)||!rr_write(remote+0x10000,code,sizeof(code)))return 0;
    mat.install_reason=7;HANDLE process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,scene->pid);
    int flushed=process&&FlushInstructionCache(process,(void*)(uintptr_t)(remote+0x10000),sizeof(code));if(process)CloseHandle(process);if(!flushed)return 0;
    mat.remote=remote;mat.slot=slot;mat.original=original;mat.scene=*scene;
    mat.install_reason=8;
    uint64_t entry=remote+0x10000;if(!rr_write(slot,&entry,8)){detach();return 0;}mat.install_reason=0;return 1;
}
static uint64_t span(int index,const char* text){
    unsigned char data[256]={0};uint64_t address=mat.remote+0x4000+(unsigned)index*256,pointer=address+16;
    int count=(int)strlen(text);if(count>110)return 0;
    memcpy(data,text,count+1);
    return rr_write(address,data,sizeof(data))?address:0;
}
static int load_bundled_shader(uint64_t renderer){
    (void)renderer;
    RR_GC_HANDLE handles[3]={0};uint64_t bundles=0,shader=0;
    mat.install_reason=20;mat.count=0;
    int all=command(RR_MAT_FN_GET_BUNDLES,Z,Z,Z,Z);
    int root=command(RR_MAT_FN_GC_PIN,reference(all,0,1),Z,Z,Z);
    if(!submit())return 0;
    bundles=mat.commands[all].result;handles[0]=mat.commands[root].result;
    uint64_t count=rr_u64(bundles+0x18);if(count>4096)goto finish;
    for(unsigned i=0;i<count&&!shader;++i){
        uint64_t bundle=rr_u64(bundles+0x20+i*8);
        if(!u_is(bundle,"AssetBundle"))continue;
        mat.install_reason=21;mat.count=0;
        int label=command(RR_MAT_FN_GET_NAME,A(bundle),Z,Z,Z);
        int labelpin=command(RR_MAT_FN_GC_PIN,reference(label,0,1),Z,Z,Z);
        if(!submit())goto finish;
        RR_GC_HANDLE labelhandle=mat.commands[labelpin].result;
        char name[160]={0};int named=u_string(mat.commands[label].result,name,sizeof(name));
        mat.count=0;command(RR_MAT_FN_GC_FREE,A(labelhandle),Z,Z,Z);
        if(!submit())goto finish;
        if(!named)continue;
        for(char* p=name;*p;++p)if(*p>='A'&&*p<='Z')*p=(char)(*p+32);
        if(strcmp(name,RR_MAT_SHADER_BUNDLE))continue;
        mat.install_reason=22;mat.count=0;
        int load=command(RR_MAT_FN_LOAD_ALL,A(bundle),Z,Z,Z);
        int pin=command(RR_MAT_FN_GC_PIN,reference(load,0,1),Z,Z,Z);
        if(!submit())goto finish;
        uint64_t request=mat.commands[load].result;
        handles[1]=mat.commands[pin].result;
        if(!u_is(request,"AssetBundleRequest"))goto finish;
        DWORD start=GetTickCount();int complete=0;
        mat.install_reason=23;
        while(GetTickCount()-start<10000&&!InterlockedCompareExchange(&material_stopping,0,0)){
            mat.count=0;int done=command(RR_MAT_FN_REQUEST_DONE,A(request),Z,Z,Z);
            if(!submit())goto finish;
            if(mat.commands[done].result&255){complete=1;break;}
            Sleep(25);
        }
        if(!complete)goto finish;
        mat.count=0;uint64_t shader_name=span(22,"Shader Graphs/Kefir_VFX_SimpleFresnelGlow");
        int shader_text=command(RR_MAT_FN_STRING_NEW,A(shader_name),Z,Z,Z);
        int found=command(RR_MAT_FN_FIND_SHADER,reference(shader_text,0,1),Z,Z,Z);
        if(!submit())goto finish;
        if(u_is(mat.commands[found].result,"Shader")){shader=rr_u64(mat.commands[found].result+0x10);goto finish;}
        mat.install_reason=24;mat.count=0;
        int assets=command(RR_MAT_FN_REQUEST_ASSETS,A(request),Z,Z,Z);
        int assetspin=command(RR_MAT_FN_GC_PIN,reference(assets,0,1),Z,Z,Z);
        if(!submit())goto finish;
        uint64_t array=mat.commands[assets].result;
        handles[2]=mat.commands[assetspin].result;
        uint64_t length=rr_u64(array+0x18);if(length>4096)goto finish;
        for(unsigned j=0;j<length&&!shader;++j){
            uint64_t asset=rr_u64(array+0x20+j*8);if(!u_is(asset,"Shader"))continue;
            mat.count=0;int title=command(RR_MAT_FN_GET_NAME,A(asset),Z,Z,Z);
            int titlepin=command(RR_MAT_FN_GC_PIN,reference(title,0,1),Z,Z,Z);
            if(!submit())goto finish;
            RR_GC_HANDLE titlehandle=mat.commands[titlepin].result;
            char text[160]={0};int read=u_string(mat.commands[title].result,text,sizeof(text));
            mat.count=0;command(RR_MAT_FN_GC_FREE,A(titlehandle),Z,Z,Z);
            if(!submit())goto finish;
            if(read&&!strcmp(text,"Shader Graphs/Kefir_VFX_SimpleFresnelGlow"))shader=rr_u64(asset+0x10);
        }
        break;
    }
finish:
    mat.count=0;for(int i=0;i<3;++i)if(handles[i])command(RR_MAT_FN_GC_FREE,A(handles[i]),Z,Z,Z);
    if(!submit())return 0;
    mat.shader=shader;return shader!=0;
}
static int initialize_shader(void){
    mat.count=0;uint64_t name=span(0,"Shader Graphs/Kefir_VFX_SimpleFresnelGlow");if(!name)return 0;
    int text=command(RR_MAT_FN_STRING_NEW,A(name),Z,Z,Z);
    int shader=command(RR_MAT_FN_FIND_SHADER,reference(text,0,1),Z,Z,Z);
    int ids[16]={0};
    for(unsigned i=0;i<sizeof(property_names)/sizeof(property_names[0]);++i){
        uint64_t value=span((int)i+1,property_names[i]);if(!value)return 0;
        int label=command(RR_MAT_FN_STRING_NEW,A(value),Z,Z,Z);
        ids[i]=command(RR_MAT_FN_PROPERTY_ID,reference(label,0,1),Z,Z,Z);
    }
    if(!submit())return 0;
    if(mat.commands[shader].result)mat.shader=rr_u64(mat.commands[shader].result+0x10);
    if(!mat.shader)return 0;
    for(unsigned i=0;i<sizeof(property_names)/sizeof(property_names[0]);++i)mat.properties[i]=(int)mat.commands[ids[i]].result;
    return 1;
}
static uint32_t float_bits(float value){uint32_t bits;memcpy(&bits,&value,4);return bits;}
static void set_float(uint64_t native,int property,float value){command(RR_MAT_FN_SET_FLOAT,A(native),A(mat.properties[property]),A(float_bits(value)),Z);}
static int palette_configure(MAT_PALETTE* p,unsigned index,uint32_t rgb){
    BR_Config* c=br_get();if(p->color==rgb&&p->power==c->cham_glow&&p->rim==c->cham_rim&&p->depth==c->cham_through_walls)return 1;
    float colors[3][4];float strength=c->cham_glow*.01f;
    for(int i=0;i<3;++i){for(int k=0;k<3;++k){float value=(float)((rgb>>(k*8))&255)/255.f;colors[i][k]=powf(value,2.2f)*strength*(i==0?.16f:i==1?.65f:1.5f);}colors[i][3]=1;}
    uint64_t storage=mat.remote+0x9000+index*64;if(!rr_write(storage,colors,sizeof(colors)))return 0;
    mat.count=0;command(RR_MAT_FN_SET_SHADER,A(p->native),A(mat.shader),Z,Z);
    for(int i=0;i<3;++i)command(RR_MAT_FN_SET_COLOR,A(p->native),A(mat.properties[i]),A(storage+i*16),Z);
    set_float(p->native,3,c->cham_rim*.01f);set_float(p->native,4,.5f);set_float(p->native,5,1);
    set_float(p->native,6,0);set_float(p->native,7,0);set_float(p->native,8,c->cham_through_walls?8.f:4.f);
    set_float(p->native,9,0);set_float(p->native,10,0);set_float(p->native,11,1);set_float(p->native,12,2);
    set_float(p->native,13,1);set_float(p->native,14,1);
    command(RR_MAT_FN_SET_QUEUE,A(p->native),A(3100),Z,Z);
    if(!submit())return 0;p->color=rgb;p->power=c->cham_glow;p->rim=c->cham_rim;p->depth=c->cham_through_walls;return 1;
}
static int palette_create(MAT_PALETTE* p,unsigned index,uint64_t source,uint32_t color){
    mat.count=0;int clone=command(RR_MAT_FN_INSTANTIATE,A(source),Z,Z,Z);
    int pin=command(RR_MAT_FN_GC_PIN,reference(clone,0,1),Z,Z,Z);
    if(!submit())return 0;
    p->object=mat.commands[clone].result;p->handle=mat.commands[pin].result;
    p->native=rr_u64(p->object+0x10);
    if(!u_is(p->object,"Material")||!p->native||!p->handle)return 0;
    p->instance_id=rr_i32(p->native+mat.instance_offset);if(!p->instance_id)return 0;
    return palette_configure(p,index,color);
}
static int shadow_restore_mode(const MAT_RENDERER* p){
    uint64_t model=p->target.visibility_model;
    if(u_is(model,"BattleCharacterVisibleModel"))return rr_i32(model+0x10)>0&&!(p->target.flags&2)?3:1;
    return p->shadow_original;
}
static void queue_shadow_restore(MAT_RENDERER* p){
    if(p->shadow_owned&&renderer_live(p)&&((rr_u32(p->target.native+RR_MAT_NATIVE_RENDER_FLAGS)>>6)&3)==1)
        command(RR_MAT_FN_SET_SHADOW,A(p->target.renderer),A(shadow_restore_mode(p)),Z,Z);
}
static int restore_renderer(MAT_RENDERER* p){
    mat.count=0;
    queue_shadow_restore(p);
    if(p->active>0&&renderer_live(p)){
        int current=command(RR_MAT_FN_GET_MATERIALS,A(p->target.renderer),Z,Z,Z);
        int owned=command(-1,reference(current,0,1),A(p->applied),A(p->original),A(mat.module+rr_mat_functions[RR_MAT_FN_WRITE_BARRIER].rva));
        command(RR_MAT_FN_SET_MATERIALS,A(p->target.renderer),reference(current,0,1),Z,reference(owned,0,3));
    }
    if(p->handle)command(RR_MAT_FN_GC_FREE,A(p->handle),Z,Z,Z);
    if(!submit())return 0;memset(p,0,sizeof(*p));return 1;
}
static int restore_all(void){
    MAT_RENDERER* batch[24];int length=0;mat.count=0;
    for(int i=0;i<RR_MATERIAL_TARGETS;++i){MAT_RENDERER* p=&mat.renderers[i];if(!p->handle)continue;
        if(length==24){if(!submit())return 0;for(int j=0;j<length;++j)memset(batch[j],0,sizeof(*batch[j]));length=0;mat.count=0;}
        queue_shadow_restore(p);
        if(p->active>0&&renderer_live(p)){
            int current=command(RR_MAT_FN_GET_MATERIALS,A(p->target.renderer),Z,Z,Z);
            int owned=command(-1,reference(current,0,1),A(p->applied),A(p->original),A(mat.module+rr_mat_functions[RR_MAT_FN_WRITE_BARRIER].rva));
            command(RR_MAT_FN_SET_MATERIALS,A(p->target.renderer),reference(current,0,1),Z,reference(owned,0,3));
        }
        command(RR_MAT_FN_GC_FREE,A(p->handle),Z,Z,Z);batch[length++]=p;
    }
    if(!submit())return 0;for(int j=0;j<length;++j)memset(batch[j],0,sizeof(*batch[j]));
    mat.count=0;
    for(int i=0;i<BR_COLOR_COUNT;++i)if(mat.palette[i].object){
        if(mat.count+2>RR_MATERIAL_COMMANDS){if(!submit())return 0;mat.count=0;}
        if(u_is(mat.palette[i].object,"Material")&&rr_u64(mat.palette[i].object+0x10)==mat.palette[i].native)
            command(RR_MAT_FN_DESTROY,A(mat.palette[i].object),Z,Z,Z);
        command(RR_MAT_FN_GC_FREE,A(mat.palette[i].handle),Z,Z,Z);
    }
    if(!submit())return 0;memset(mat.palette,0,sizeof(mat.palette));mat.shader=0;return 1;
}
/* A despawning outfit can have dozens of renderers. Restore a bounded group
   in one game update instead of waiting a separate frame for each renderer. */
static int restore_batch(MAT_RENDERER** rows,int count){
    mat.count=0;
    for(int i=0;i<count;++i){MAT_RENDERER* p=rows[i];
        queue_shadow_restore(p);
        if(p->active>0&&renderer_live(p)){
            int current=command(RR_MAT_FN_GET_MATERIALS,A(p->target.renderer),Z,Z,Z);
            int owned=command(-1,reference(current,0,1),A(p->applied),A(p->original),A(mat.module+rr_mat_functions[RR_MAT_FN_WRITE_BARRIER].rva));
            command(RR_MAT_FN_SET_MATERIALS,A(p->target.renderer),reference(current,0,1),Z,reference(owned,0,3));
        }
        if(p->handle)command(RR_MAT_FN_GC_FREE,A(p->handle),Z,Z,Z);
    }
    if(!submit())return 0;
    for(int i=0;i<count;++i)memset(rows[i],0,sizeof(*rows[i]));return 1;
}
static int capture_renderer(MAT_RENDERER* p,const RR_MATERIAL_TARGET* target){
    mat.count=0;int get=command(RR_MAT_FN_GET_MATERIALS,A(target->renderer),Z,Z,Z);
    int pin=command(RR_MAT_FN_GC_PIN,reference(get,0,1),Z,Z,Z);
    if(!submit())return 0;
    *p=(MAT_RENDERER){0};p->target=*target;p->original=mat.commands[get].result;p->handle=mat.commands[pin].result;
    uint64_t count=rr_u64(p->original+0x18);
    if(!p->handle||count>32){restore_renderer(p);return 0;}p->length=(uint32_t)count;
    if(!material_source(p->original))p->active=-1;
    return 1;
}
static int apply_renderer(MAT_RENDERER* p,MAT_PALETTE* material){
    if(!renderer_live(p))return 0;
    mat.count=0;uint64_t source=material_source(p->original),klass=u_klass(source);
    if(!u_is(source,"Material"))return 0;
    /* Record ownership before publishing: a timeout after SetMaterials still
       requires restoring this renderer when the in-flight batch completes. */
    p->applied=material->object;p->applied_id=material->instance_id;p->active=1;
    int array=command(RR_MAT_FN_ARRAY_NEW,A(klass),A(p->length),Z,Z);
    int pin=command(RR_MAT_FN_GC_PIN,reference(array,0,1),Z,Z,Z);
    for(unsigned i=0;i<p->length;++i)
        command(RR_MAT_FN_WRITE_BARRIER,reference(array,0,1),reference(array,0x20+i*8,1),A(material->object),Z);
    command(RR_MAT_FN_SET_MATERIALS,A(p->target.renderer),reference(array,0,1),Z,Z);
    int verify=command(RR_MAT_FN_GET_MATERIALS,A(p->target.renderer),Z,Z,Z);
    int okay=command(-1,reference(verify,0,1),A(material->object),Z,Z);
    command(RR_MAT_FN_GC_FREE,reference(pin,0,1),Z,Z,Z);
    if(!submit())return 0;
    if(!mat.commands[okay].result)return 0;p->applied=material->object;p->active=1;return 1;
}
#define MAT_BATCH 24
static int capture_batch(MAT_RENDERER** slots,const RR_MATERIAL_TARGET** targets,int n){
    int get[MAT_BATCH],pin[MAT_BATCH];mat.count=0;
    for(int i=0;i<n;++i){get[i]=command(RR_MAT_FN_GET_MATERIALS,A(targets[i]->renderer),Z,Z,Z);pin[i]=command(RR_MAT_FN_GC_PIN,reference(get[i],0,1),Z,Z,Z);}
    if(!submit()){++perf.capture_submit_fail;perf.last_fail_count=(int)mat.count;int ok=0;for(int i=0;i<n;++i)ok+=capture_renderer(slots[i],targets[i]);return ok;}
    ++perf.capture_submit_ok;
    RR_GC_HANDLE bad[MAT_BATCH];int bad_count=0,ok=0;
    for(int i=0;i<n;++i){MAT_RENDERER* p=slots[i];*p=(MAT_RENDERER){0};
        uint64_t original=mat.commands[get[i]].result;RR_GC_HANDLE handle=mat.commands[pin[i]].result;
        uint64_t count=handle?rr_u64(original+0x18):0;
        if(!handle||count>32){if(handle)bad[bad_count++]=handle;continue;}
        p->target=*targets[i];p->original=original;p->handle=handle;p->length=(uint32_t)count;
        if(!material_source(original))p->active=-1;
        ++ok;
    }
    if(bad_count){mat.count=0;for(int i=0;i<bad_count;++i)command(RR_MAT_FN_GC_FREE,A(bad[i]),Z,Z,Z);submit();}
    return ok;
}
/* Patches as many renderers as fit one command batch; returns how many it consumed. */
static int apply_batch(MAT_RENDERER** rows,int n){
    int array[MAT_BATCH],pin[MAT_BATCH],okay[MAT_BATCH],used[MAT_BATCH],taken=0,consumed=0;mat.count=0;
    for(;consumed<n&&taken<MAT_BATCH;++consumed){MAT_RENDERER* p=rows[consumed];if(!p)continue;MAT_PALETTE* material=&mat.palette[p->target.palette];
        if(mat.count+p->length+6>RR_MATERIAL_COMMANDS){if(taken)break;restore_renderer(p);continue;}
        uint64_t source=material_source(p->original),klass=u_klass(source);
        if(!renderer_live(p)||!u_is(source,"Material")){if(taken)break;restore_renderer(p);mat.count=0;continue;}
        p->applied=material->object;p->applied_id=material->instance_id;p->active=1;
        array[taken]=command(RR_MAT_FN_ARRAY_NEW,A(klass),A(p->length),Z,Z);
        pin[taken]=command(RR_MAT_FN_GC_PIN,reference(array[taken],0,1),Z,Z,Z);
        for(unsigned k=0;k<p->length;++k)command(RR_MAT_FN_WRITE_BARRIER,reference(array[taken],0,1),reference(array[taken],0x20+k*8,1),A(material->object),Z);
        command(RR_MAT_FN_SET_MATERIALS,A(p->target.renderer),reference(array[taken],0,1),Z,Z);
        int verify=command(RR_MAT_FN_GET_MATERIALS,A(p->target.renderer),Z,Z,Z);
        okay[taken]=command(-1,reference(verify,0,1),A(material->object),Z,Z);
        command(RR_MAT_FN_GC_FREE,reference(pin[taken],0,1),Z,Z,Z);used[taken]=consumed;++taken;
    }
    if(!taken)return consumed?consumed:1;
    if(!submit()){++perf.apply_submit_fail;perf.last_fail_count=(int)mat.count;for(int i=0;i<taken;++i)restore_renderer(rows[used[i]]);return consumed;}
    ++perf.apply_submit_ok;
    int failed[MAT_BATCH],failed_count=0;
    for(int i=0;i<taken;++i)if(!mat.commands[okay[i]].result)failed[failed_count++]=used[i];
    for(int i=0;i<failed_count;++i)restore_renderer(rows[failed[i]]);
    return consumed;
}
static int material_ids_match(const int32_t* ids,unsigned count,unsigned length,int active,int32_t expected){
    if(count>32)return 0;
    if(active<0){for(unsigned i=0;i<count;++i)if(ids[i])return 0;return 1;}
    if(!expected||count!=length)return 0;
    for(unsigned i=0;i<count;++i)if(ids[i]!=expected)return 0;return 1;
}
static void material_read_many(RR_RD_REQ* requests,int count){
    if(!count)return;
    if(rr_read_batch(requests,count)==count)return;
    /* Retry failed/unsupported batches individually. Failed reads stay zero,
       and therefore never establish a valid renderer identity. */
    for(int i=0;i<count;++i){memset(requests[i].dst,0,requests[i].size);rr_read(requests[i].addr,requests[i].dst,requests[i].size);}
}
/* The guarded Unity getter reads a vector of 32-bit instance IDs at +0x140.
   Audit every cached renderer with bounded read batches, without allocating
   managed arrays or waiting one frame per group of 16. Empty LODs are checked
   too: once Unity populates them they are captured and patched this tick. */
static int audit_renderers(void){
    mat.repaired_count=0;
    MAT_RENDERER* dirty[RR_MATERIAL_TARGETS];int dirty_count=0;
    for(int cursor=0;cursor<RR_MATERIAL_TARGETS;){
        MAT_RENDERER* rows[32];unsigned char managed[32][24]={{0}},native[32][64]={{0}},again[32][24]={{0}};
        int32_t ids[32][32]={{0}};uint64_t pointers[32]={0},lengths[32]={0};
        RR_RD_REQ requests[64];int count=0,reads=0,valid[32]={0};
        while(cursor<RR_MATERIAL_TARGETS&&count<32){MAT_RENDERER* p=&mat.renderers[cursor++];if(!p->handle||!p->active)continue;
            rows[count]=p;
            requests[reads++]=(RR_RD_REQ){p->target.renderer,24,managed[count]};
            requests[reads++]=(RR_RD_REQ){p->target.native+RR_MAT_NATIVE_RENDER_FLAGS,64,native[count]};++count;
        }
        material_read_many(requests,reads);reads=0;
        for(int i=0;i<count;++i){uint64_t klass=0,object=0;memcpy(&klass,managed[i],8);memcpy(&object,managed[i]+16,8);
            if(!klass||!object)continue; /* transient failed read */
            if(klass!=rows[i]->target.klass||object!=rows[i]->target.native){dirty[dirty_count++]=rows[i];continue;}
            memcpy(&pointers[i],native[i]+0x28,8);memcpy(&lengths[i],native[i]+0x38,8);
            if(lengths[i]>32||(lengths[i]&&!rr_user_range(pointers[i],(size_t)lengths[i]*4)))continue;
            valid[i]=1;
            if(lengths[i])requests[reads++]=(RR_RD_REQ){pointers[i],(uint32_t)lengths[i]*4,ids[i]};
        }
        material_read_many(requests,reads);reads=0;
        for(int i=0;i<count;++i)if(valid[i])requests[reads++]=(RR_RD_REQ){rows[i]->target.native+RR_MAT_NATIVE_MATERIALS,24,again[i]};
        material_read_many(requests,reads);mat.count=0;
        for(int i=0;i<count;++i){if(!valid[i])continue;MAT_RENDERER* p=rows[i];
            /* A concurrent LOD switch can replace this vector between reads.
               Defer rather than treating a mixed sample as an ownership loss. */
            uint64_t checked_pointer=0,checked_length=0;memcpy(&checked_pointer,again[i],8);memcpy(&checked_length,again[i]+16,8);
            if(checked_pointer!=pointers[i]||checked_length!=lengths[i])continue;
            ++perf.native_checked;
            int32_t expected=p->applied_id;
            if(!material_ids_match(ids[i],(unsigned)lengths[i],p->length,p->active,expected)){
                dirty[dirty_count++]=p;++perf.audit_changed;continue;
            }
            uint32_t flags=0;memcpy(&flags,native[i],4);int shadow=(flags>>6)&3;
            if(p->active>0&&(p->target.flags&1)&&shadow==3){
                if(!p->shadow_owned)p->shadow_original=shadow;p->shadow_owned=1;
                command(RR_MAT_FN_SET_SHADOW,A(p->target.renderer),A(1),Z,Z);
                ++perf.shadow_forced;
            }else if(p->shadow_owned&&!(p->target.flags&1)){
                queue_shadow_restore(p);p->shadow_owned=0;
            }
        }
        if(!submit())return 0;
    }
    for(int i=0;i<dirty_count;++i)mat.repaired[mat.repaired_count++]=dirty[i]->target.renderer;
    for(int at=0;at<dirty_count;at+=24){int count=dirty_count-at<24?dirty_count-at:24;if(!restore_batch(dirty+at,count))return 0;}
    return 1;
}
static void material_update(const RR_PLAYER* players,int count){
    if(InterlockedCompareExchange(&material_stopping,0,0))return;
    AcquireSRWLockExclusive(&material_lock);BR_Config* c=br_get();DWORD now=GetTickCount();
    if(InterlockedCompareExchange(&material_stopping,0,0))goto done;
    /* Unity animates replaced materials itself. Rebuilding bindings at pose
       sampling rates competes with ESP and allocates on the game thread. */
    uint64_t state=UINT64_C(1469598103934665603);
    for(int i=0;i<count;++i)if(players[i].valid&&!players[i].is_vehicle&&!players[i].is_loot){
        state=(state^players[i].addr)*UINT64_C(1099511628211);
        state=(state^(unsigned)players[i].inveh^(uint64_t)(unsigned)players[i].vehicle_id<<8^
               (uint64_t)(unsigned)players[i].hidden_in_object<<40)*UINT64_C(1099511628211);
    }
    if(now-mat.at<150&&(state==mat.player_state||now-mat.at<50)){ReleaseSRWLockExclusive(&material_lock);return;}
    mat.at=now;mat.player_state=state;
    if(mat.scene.pid&&mat.scene.pid!=g_rr_pid)memset(&mat,0,sizeof(mat));
    /* Rebind a new active scene before retrying failed calls on its old owner. */
    RR_MATERIAL_SCENE live_scene={0};
    if(mat.remote&&game_material_scene(&live_scene)&&live_scene.pid==mat.scene.pid&&
       (live_scene.owner!=mat.scene.owner||live_scene.world!=mat.scene.world)){
        c->telem_material_state=1;if(!detach())goto done;
        mat.failed=0;mat.fail_site=0;mat.retries=0;
        if(!install(&live_scene))goto done;
        if(!restore_all()){FAIL(2);goto done;}
    }
    if(mat.failed&&c->enabled&&c->cham_native&&(c->cham_on||c->vehicle_chams)&&mat.retries<5&&now-mat.failed_at>=3000){
        /* A failed batch leaves GC-rooted originals behind. Try the normal restore path again;
           only a clean restore and detach clears the failure, otherwise it stays failed. */
        int site=mat.fail_site;unsigned retries=mat.retries+1;
        mat.failed=0;
        if(!mat.remote||(restore_all()&&detach())){memset(&mat,0,sizeof(mat));mat.retries=retries;}
        else{FAIL(site);mat.retries=retries;}
    }
    c->telem_material_fail=mat.failed?mat.fail_site:0;
    if(!c->enabled||!c->cham_native||(!c->cham_on&&!c->vehicle_chams)){
        if(mat.remote&&!mat.failed){if(restore_all()&&detach())memset(&mat,0,sizeof(mat));else FAIL(1);}
        c->telem_material_fail=mat.failed?mat.fail_site:0;
        c->telem_material_state=mat.failed?4:0;c->telem_material_renderers=0;c->telem_material_candidates=0;c->telem_material_resolved=0;goto done;
    }
    RR_MATERIAL_SCENE scene={0};if(!game_material_scene(&scene)){c->telem_material_state=1;goto done;}
    if(mat.scene.pid&&mat.scene.pid!=scene.pid){memset(&mat,0,sizeof(mat));}
    if(mat.failed){c->telem_material_state=4;goto done;}
    if(mat.remote&&(mat.scene.owner!=scene.owner||mat.scene.world!=scene.world)){
        /* Old scene renderers are disposed by Unity. New calls use its new
           owner; retain old GC handles until the new dispatcher is active. */
        if(!detach()){FAIL(2);goto done;}mat.shader=0;
    }
    if(!mat.remote){if(!install(&scene)){c->telem_material_state=1;goto done;}}
    static RR_MATERIAL_TARGET targets[RR_MATERIAL_TARGETS];int total=game_material_targets(targets,RR_MATERIAL_TARGETS,players,count);
    c->telem_material_candidates=game_material_candidate_count();c->telem_material_resolved=game_material_resolved_count();
    if(total<0){c->telem_material_state=1;goto done;}
    if(!mat.shader&&!initialize_shader()){
        if(total<1||!load_bundled_shader(targets[0].renderer)||!initialize_shader()){c->telem_material_state=3;goto done;}
    }
    memset(&perf,0,sizeof(perf));
    if(!audit_renderers()){FAIL(6);goto done;}
    ++mat.generation;
    static MAT_RENDERER* fresh_slot[RR_MATERIAL_TARGETS];static const RR_MATERIAL_TARGET* fresh_target[RR_MATERIAL_TARGETS];
    static MAT_RENDERER* pending[RR_MATERIAL_TARGETS];
    int fresh=0,queued=0,free_cursor=0;DWORD began=GetTickCount();
    for(int i=0;i<total;++i){RR_MATERIAL_TARGET* target=&targets[i];if(target->palette>=BR_COLOR_COUNT)continue;
        for(unsigned j=0;j<mat.repaired_count;++j)if(mat.repaired[j]==target->renderer){target->flags|=4u;break;}
        MAT_RENDERER* patch=NULL;
        for(int j=0;j<RR_MATERIAL_TARGETS;++j){MAT_RENDERER* row=&mat.renderers[j];
            if(row->handle&&row->target.renderer==target->renderer&&row->target.native==target->native){patch=row;break;}
        }
        if(!patch){
            while(free_cursor<RR_MATERIAL_TARGETS&&mat.renderers[free_cursor].handle)++free_cursor;
            if(free_cursor>=RR_MATERIAL_TARGETS)continue;
            fresh_slot[fresh]=&mat.renderers[free_cursor++];fresh_target[fresh++]=target;continue;
        }
        patch->seen=mat.generation;patch->missed=0;patch->target=*target;
        if(patch->active<0)continue;
        MAT_PALETTE* palette=&mat.palette[target->palette];
        if(!palette->object){uint64_t source=material_source(patch->original);if(!palette_create(palette,target->palette,source,target->color)){FAIL(3);break;}}
        else if(!palette_configure(palette,target->palette,target->color)){FAIL(4);break;}
        if(!patch->active||patch->applied!=palette->object)pending[queued++]=patch;
    }
    /* A missing material must precede routine visible/hidden color changes.
       Otherwise a seated/rebound character at the end of the roster can wait
       multiple update budgets while already-visible players change palettes. */
    const int pending_count=queued;int urgent=0;
    for(int i=0;i<queued;++i)if(!pending[i]->active||(pending[i]->target.flags&4)){
        MAT_RENDERER* swap=pending[urgent];pending[urgent++]=pending[i];pending[i]=swap;
    }
    for(int i=0,at=0;i<fresh;++i)if(fresh_target[i]->flags&4){
        MAT_RENDERER* slot=fresh_slot[at];const RR_MATERIAL_TARGET* target=fresh_target[at];
        fresh_slot[at]=fresh_slot[i];fresh_target[at++]=fresh_target[i];fresh_slot[i]=slot;fresh_target[i]=target;
    }
    for(int at=0;at<urgent&&!mat.failed;)at+=apply_batch(pending+at,urgent-at);
    /* Fresh renderers are captured and applied as one per-chunk round trip instead of
       capturing everything first: the longer a freshly captured renderer waits before
       its SetMaterials call, the likelier the game has already replaced or rebound it
       (common for pooled/animated crowd characters), so the gap between capture and
       apply is kept to a single batch rather than the whole fresh set. */
    int stale_at_apply=0;
    for(int at=0;at<fresh&&!mat.failed&&GetTickCount()-began<180;at+=MAT_BATCH){
        int n=fresh-at<MAT_BATCH?fresh-at:MAT_BATCH;
        perf.captured+=capture_batch(fresh_slot+at,fresh_target+at,n);
        int chunk_queued=0;static MAT_RENDERER* chunk_pending[MAT_BATCH];
        for(int k=0;k<n&&!mat.failed;++k){MAT_RENDERER* patch=fresh_slot[at+k];if(!patch->handle)continue;
            const RR_MATERIAL_TARGET* target=fresh_target[at+k];patch->seen=mat.generation;patch->missed=0;patch->target=*target;
            if(patch->active<0)continue;
            MAT_PALETTE* palette=&mat.palette[target->palette];
            if(!palette->object){uint64_t source=material_source(patch->original);if(!palette_create(palette,target->palette,source,target->color)){FAIL(3);break;}}
            else if(!palette_configure(palette,target->palette,target->color)){FAIL(4);break;}
            chunk_pending[chunk_queued++]=patch;
        }
        queued+=chunk_queued;
        for(int at2=0;at2<chunk_queued&&!mat.failed;){
            int before=perf.apply_submit_ok+perf.apply_submit_fail;
            int consumed=apply_batch(chunk_pending+at2,chunk_queued-at2);
            if(perf.apply_submit_ok+perf.apply_submit_fail==before)stale_at_apply+=consumed;
            at2+=consumed;
        }
    }
    perf.fresh=fresh;perf.queued=queued;perf.stale_at_apply=stale_at_apply;
    for(int at=urgent;at<pending_count&&!mat.failed&&GetTickCount()-began<180;)at+=apply_batch(pending+at,pending_count-at);
    int active=0;
    for(int i=0;i<RR_MATERIAL_TARGETS;++i)if(mat.renderers[i].handle&&mat.renderers[i].active>0)++active;
    /* A character absent from one tick's resolved target list is usually a transient dictionary
       miss, not gone for good: tearing it down immediately only to recapture it next tick is what
       kept the renderer count from ever converging. Give it a few ticks' grace, and only actually
       restore it once it is genuinely gone (disposed) or has been missing for a while. */
    MAT_RENDERER* expired[24];int expired_count=0;
    for(int i=0;i<RR_MATERIAL_TARGETS&&!mat.failed;++i){MAT_RENDERER* row=&mat.renderers[i];if(!row->handle||row->seen==mat.generation)continue;
        if(!renderer_live(row)||++row->missed>=4){++perf.unseen_restored;expired[expired_count++]=row;
            if(expired_count==24){if(!restore_batch(expired,expired_count))FAIL(5);expired_count=0;}
        }
    }
    if(expired_count&&!mat.failed&&!restore_batch(expired,expired_count))FAIL(5);
    perf.applied=active;
    perf.tick_ms=GetTickCount()-now;
    if(!mat.failed&&active)mat.retries=0;
    c->telem_material_fail=mat.failed?mat.fail_site:0;
    c->telem_material_renderers=active;c->telem_material_state=mat.failed?4:active?2:1;
done:
    ReleaseSRWLockExclusive(&material_lock);
}
int rr_materials_perf_text(char* out,size_t size){
    return snprintf(out,size,"  perf tick_ms=%lu fresh=%d captured=%d queued=%d active=%d audit_changed=%d unseen_restored=%d install_reason=%d capture_ok=%d capture_fail=%d apply_ok=%d apply_fail=%d last_fail_count=%d stale_at_apply=%d checked=%d shadow_forced=%d",
        (unsigned long)perf.tick_ms,perf.fresh,perf.captured,perf.queued,perf.applied,perf.audit_changed,perf.unseen_restored,mat.install_reason,
        perf.capture_submit_ok,perf.capture_submit_fail,perf.apply_submit_ok,perf.apply_submit_fail,perf.last_fail_count,perf.stale_at_apply,perf.native_checked,perf.shadow_forced);
}
static DWORD WINAPI material_thread(LPVOID ignored){
    (void)ignored;static RR_PLAYER players[RR_MAX_PLAYERS];
    while(!InterlockedCompareExchange(&material_stopping,0,0)){
        AcquireSRWLockShared(&material_snapshot_lock);int count=material_player_count;
        memcpy(players,material_players,(size_t)count*sizeof(players[0]));ReleaseSRWLockShared(&material_snapshot_lock);
        material_update(players,count);Sleep(10);
    }return 0;
}
void rr_materials_tick(const RR_PLAYER* players,int count){
    if(!players||count<0||count>RR_MAX_PLAYERS||InterlockedCompareExchange(&material_stopping,0,0))return;
    DWORD now=GetTickCount();if(now-material_snapshot_at<16)return;
    /* The ESP reader publishes at pose rates and must never wait for chams. */
    if(!TryAcquireSRWLockExclusive(&material_snapshot_lock))return;
    memcpy(material_players,players,(size_t)count*sizeof(players[0]));material_player_count=count;material_snapshot_at=now;ReleaseSRWLockExclusive(&material_snapshot_lock);
    if(!InterlockedCompareExchange(&material_worker_started,1,0)){
        material_worker=CreateThread(NULL,0,material_thread,NULL,0,NULL);
        if(!material_worker)InterlockedExchange(&material_worker_started,0);
    }
}
void rr_materials_shutdown(void){
    InterlockedExchange(&material_stopping,1);
    if(material_worker){WaitForSingleObject(material_worker,4000);CloseHandle(material_worker);material_worker=NULL;}
    AcquireSRWLockExclusive(&material_lock);
    if(mat.remote){
        DWORD start=GetTickCount();while(rr_u32(mat.remote+32)==2&&GetTickCount()-start<2000)Sleep(1);
        uint32_t pending=rr_u32(mat.remote+32);
        if(pending==1){uint32_t zero=0;rr_write(mat.remote+32,&zero,4);}
        RR_MATERIAL_SCENE scene={0};int current=game_material_scene(&scene)&&scene.owner==mat.scene.owner&&scene.world==mat.scene.world;
        if(!current){detach();}
        else if(!rr_u32(mat.remote+32)&&!rr_u32(mat.remote+0x3F00)){mat.failed=0;if(restore_all())detach();}
    }
    ReleaseSRWLockExclusive(&material_lock);
}
