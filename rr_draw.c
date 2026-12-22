/* rr_draw.c - Render ROB RUN snapshots with the gpu.cpp drawing interface.
 *
 * The frame includes player labels, boxes, radar, world markers, vehicle hulls
 * and a skinned reference body. Full-rig poses are filtered in world space
 * before projection. When a rig is unavailable, estimated body points keep
 * basic markers visible. rr_game.c supplies snapshots; this module draws them.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

#include "gpu.h"
#include "menu_bridge.h"
#include "rr_game.h"
#include "rr_draw.h"
#include "rr_hitbox.h"
#include "rr_hitgroups.h"
#include "rr_cham_model.h"
#include "rr_body_joints.h"
#include "rr_skeleton_topology.h"
#include "rr_vehicle_cham_model.h"
#include "rr_camera_geometry.h"
#include "rr_weapon.h"
#include "rr_world_mesh.h"
#include "rr_cargo_filter.h"

typedef struct { RR_V3 point; DWORD at; int valid; } RR_DRAW_TARGET;
static SRWLOCK target_lock=SRWLOCK_INIT;
static RR_DRAW_TARGET targets[2];
void rr_draw_target(int mode,const RR_V3* point){
    if(mode<0||mode>1)return;
    RR_DRAW_TARGET value={0};
    if(point&&isfinite(point->x)&&isfinite(point->y)&&isfinite(point->z)){
        value.point=*point;value.at=GetTickCount();value.valid=1;
    }
    AcquireSRWLockExclusive(&target_lock);targets[mode]=value;ReleaseSRWLockExclusive(&target_lock);
}
static void draw_target_lines(const RR_CAMERA* cam,int width,int height,const BR_Config* config){
    if(!cam||!cam->valid||config->menu_open)return;
    RR_DRAW_TARGET snapshot[2];
    AcquireSRWLockShared(&target_lock);memcpy(snapshot,targets,sizeof(snapshot));ReleaseSRWLockShared(&target_lock);
    DWORD now=GetTickCount();
    for(int mode=0;mode<2;++mode){
        int line=mode?config->mb_target_line:config->aa_target_line;

        if(!(mode?config->mb_on:config->aa_on)||!line)continue;
        if(!snapshot[mode].valid||now-snapshot[mode].at>50)continue;
        float x,y;
        if(!game_w2s(cam,&snapshot[mode].point,width,height,&x,&y)||!isfinite(x)||!isfinite(y)||
           x<0||y<0||x>=width||y>=height)continue;
        RGBA color=mode?RRGB(255,176,66):RRGB(86,168,255);
        if(line){
            r_line_c(width*.5f,height*.5f,x,y,RARGB(210,8,10,14),3.f);
            r_line_c(width*.5f,height*.5f,x,y,color,1.5f);
        }

    }
}



static RGBA slot_color(int i) {
    BR_Config* b = br_get();
    if (i < 0 || i >= BR_COLOR_COUNT) return RRGB(255, 255, 255);
    const unsigned char* c = b->color[i].rgb;
    return RARGB(255, c[0], c[1], c[2]);
}

/* Map replicated role names to marker colors for cops, robbers and civilians. */
static RGBA role_color(const char* role) {
    if (strstr(role, "cop")) return slot_color(BR_COLOR_COP);
    if (strstr(role, "robber")) return slot_color(BR_COLOR_ROBBER);
    if (strstr(role, "hubber") || strstr(role, "civilian")) return slot_color(BR_COLOR_CIVILIAN);
    if (strstr(role, "citizen")) return slot_color(BR_COLOR_CITIZEN);
    return 0;
}

/* Player ESP display filters. Mirrors rr_aim_target_allowed's role/relationship
   checks so the overlay and the aimbot agree on who counts as clan, police,
   a civilian, a party/team member or downed.
   Role/downed checks only make sense for real players: loot and vehicle
   entries carry an empty role and a default (non-knocked-out) downed state,
   so this must never run before is_loot/is_vehicle have excluded them. */
static int esp_ignore_player(const RR_PLAYER* p, const BR_Config* b) {
    if (b->esp_ignore_downed && p->downed == 1) return 1;
    if (b->esp_ignore_party && (p->relationships & RR_REL_PARTY)) return 1;
    if (b->esp_ignore_team && (p->relationships & RR_REL_TEAM)) return 1;
    if (!p->role[0] && (b->esp_ignore_civilians || b->esp_ignore_police)) return 1;
    if (b->esp_ignore_police && (strstr(p->role, "cop") || strstr(p->role, "police"))) return 1;
    if (b->esp_ignore_civilians && (strstr(p->role, "civilian") || strstr(p->role, "citizen") ||
        strstr(p->role, "hubber") || strstr(p->role, "settler"))) return 1;
    return 0;
}
/* Adds the clan/police relationship filter on top of the role-based checks
   above. Same loot/vehicle-must-already-be-excluded restriction applies. */
static int esp_player_allowed(const RR_PLAYER* p, const BR_Config* b) {
    return rr_relationship_allowed(p->relationships, b->show_clan, b->show_police) &&
           !esp_ignore_player(p, b);
}

static RGBA player_slot_state(int index,int state){
    RGBA visible=slot_color(index);
    if(!br_get()->visibility_colors||state==RR_VIS_VISIBLE)return visible;
    RGBA occluded=slot_color(br_color_hidden_index(index));
    if(state==RR_VIS_OCCLUDED)return occluded;
    /* No valid geometry is neither a clear ray nor a confirmed wall hit.
       Keep its hue neutral between the two user-defined endpoints. */
    unsigned result=0xFF000000u;
    for(int shift=0;shift<24;shift+=8){
        unsigned a=(visible>>shift)&255,b=(occluded>>shift)&255;
        result|=((a*3+b*2+2)/5)<<shift;
    }
    return result;
}

static int player_color_slot(const RR_PLAYER* p) {
    int index=0;
    if(p->relationships&RR_REL_CLAN)index=BR_COLOR_CLAN;
    else if(p->relationships&RR_REL_POLICE)index=BR_COLOR_COWORKER;
    else if(p->dead)index=5;
    else if(strstr(p->role,"cop"))index=BR_COLOR_COP;
    else if(strstr(p->role,"robber"))index=BR_COLOR_ROBBER;
    else if(strstr(p->role,"hubber")||strstr(p->role,"civilian"))index=BR_COLOR_CIVILIAN;
    else if(strstr(p->role,"citizen"))index=BR_COLOR_CITIZEN;
    return index;
}
static RGBA player_color(const RR_PLAYER* p){return player_slot_state(player_color_slot(p),p->visibility);}
static int player_body_color_slot(const RR_PLAYER* p){
    return (p->relationships&RR_REL_PARTY)?BR_COLOR_PARTY:player_color_slot(p);
}
static RGBA player_body_color(const RR_PLAYER* p,RGBA base){
    /* Party applies to body visuals while preserving the caller's opacity. */
    if(!(p->relationships&RR_REL_PARTY))return base;
    return (player_slot_state(BR_COLOR_PARTY,p->visibility)&0xFFFFFFu)|(base&0xFF000000u);
}
static RGBA player_part_color(const RR_PLAYER* p,int state,RGBA base){
    return (player_slot_state(player_body_color_slot(p),state)&0xFFFFFFu)|(base&0xFF000000u);
}
static RGBA part_color_mix(RGBA a,RGBA b,float t){
    unsigned result=0;t=fmaxf(0,fminf(1,t));
    for(int shift=0;shift<=24;shift+=8){
        float x=(float)((a>>shift)&255),y=(float)((b>>shift)&255);
        result|=(unsigned)(x+(y-x)*t+.5f)<<shift;
    }
    return result;
}
static RGBA limb_color_palette(const RR_PLAYER* p,int a,int b,float t,const RGBA* palette){
    int valid=p->visibility_parts==(p->full_rig?1:2);
    int start=valid?p->bone_visibility[a]:RR_VIS_UNKNOWN;
    int mid=valid?p->limb_visibility[b]:RR_VIS_UNKNOWN;
    int end=valid?p->bone_visibility[b]:RR_VIS_UNKNOWN;
    if(start>RR_VIS_VISIBLE)start=RR_VIS_UNKNOWN;
    if(mid>RR_VIS_VISIBLE)mid=RR_VIS_UNKNOWN;
    if(end>RR_VIS_VISIBLE)end=RR_VIS_UNKNOWN;
    if(t<=.5f)return part_color_mix(palette[start],palette[mid],t*2);
    return part_color_mix(palette[mid],palette[end],t*2-1);
}
static RGBA limb_color(const RR_PLAYER* p,int a,int b,float t,RGBA base){
    if(!br_get()->visibility_colors)return base;
    RGBA palette[3];for(int i=0;i<3;++i)palette[i]=player_part_color(p,i,base);
    return limb_color_palette(p,a,b,t,palette);
}

static float player_text_height(float size){return ceilf(size*1.4f)+2.f;}
static void player_text(float x,float y,const char* text,RGBA color,int flags,float size){
    if(!text||!*text)return;
    gpu_font(size);
    int opacity=br_get()->esp_text_bg;
    if(opacity>0){
        float width=r_text_width(text),left=x;
        if(flags&RT_CENTER)left-=width*.5f;else if(flags&RT_RIGHT)left-=width;
        unsigned alpha=(unsigned)(RA(color)*(opacity>100?100:opacity)/100);
        r_panel(left-3.f,y-1.f,width+6.f,player_text_height(size),fminf(4.f,size*.3f),RARGB(alpha,0,0,0),0);
    }
    r_text(x,y,text,color,flags|RT_OUTLINE);
}
static float label_above(float* cursor,float height){
    float y=*cursor-height;*cursor=y-2.0f;return y;
}

static void corner_box(float x, float y, float w, float h, RGBA col, float stroke) {
    float cx = w * 0.28f;
    float cy = h * 0.28f;
    if (cx < 3) cx = 3;
    if (cy < 3) cy = 3;
    float l = x, t = y, r = x + w, b = y + h;
    gpu_pen(col, stroke);
    r_line(l, t, l + cx, t);
    r_line(l, t, l, t + cy);
    r_line(r, t, r - cx, t);
    r_line(r, t, r, t + cy);
    r_line(l, b, l + cx, b);
    r_line(l, b, l, b - cy);
    r_line(r, b, r - cx, b);
    r_line(r, b, r, b - cy);
}

typedef struct {
    uint64_t object, rig;
    int32_t id;
    uint32_t sampled_at;
    uint32_t last_used;
    int crouch, dead, inveh, full_rig;
    RR_V3 root;
    RR_V3 anchors[RR_MAX_BONES + 2]; /* feet, head, then skeleton points */
    float skin[RR_CHAM_BONES][12];
} CHAM_VISUAL_POSE;



static const CHAM_VISUAL_POSE* cham_visual_pose(const RR_PLAYER* p) {
    static CHAM_VISUAL_POSE poses[RR_MAX_PLAYERS];
    static uint32_t serial;
    ++serial;
    CHAM_VISUAL_POSE* previous = &poses[0];
    for (int i = 0; i < RR_MAX_PLAYERS; ++i) {
        CHAM_VISUAL_POSE* candidate = &poses[i];
        if (candidate->object == p->addr && candidate->id == p->id && candidate->rig == p->cham_rig) {
            previous = candidate;
            break;
        }
        if (serial - candidate->last_used > serial - previous->last_used) previous = candidate;
    }
    previous->last_used = serial;
    int same = previous->object == p->addr && previous->id == p->id && previous->rig == p->cham_rig &&
               previous->crouch == p->crouch && previous->dead == p->dead && previous->inveh == p->inveh &&
               previous->full_rig == p->full_rig;
    uint32_t elapsed = p->cham_sample_at - previous->sampled_at;
    if (same && elapsed == 0) {
        
        return previous;
    }

    const float* first_bone = p->cham_skin[0];
    /* A skin matrix includes the inverse bind transform. Its translation
       moves as the torso rotates, even when the character root is stationary. */
    RR_V3 root = p->mesh_bones ? p->pos :
        (RR_V3){first_bone[3], first_bone[7], first_bone[11]};
    float dx = root.x - previous->root.x;
    float dy = root.y - previous->root.y;
    float dz = root.z - previous->root.z;
    int reset = !same || elapsed >= 100 || dx*dx + dy*dy + dz*dz > 0.64f;
    
    /* Keep the filtered rig close to the current pose while damping small
     * animation jitter. A long filter makes moving targets visibly trail. */
    float blend = (float)elapsed / ((float)elapsed + 3.0f);
    if (reset) {
        memcpy(previous->skin, p->cham_skin, sizeof(previous->skin));
    } else {
        /* Carry the entire pose with the live root immediately. Filter only
         * the remaining bone motion so the body stays with the runner. */
        for (int bone = 0; bone < RR_CHAM_BONES; ++bone) {
            float* smoothed = previous->skin[bone];
            const float* live = p->cham_skin[bone];
            if(!isfinite(live[0]) || !isfinite(smoothed[0])) {
                memcpy(smoothed,live,sizeof(previous->skin[bone]));continue;
            }
            /* Keep the root and torso responsive; damp arm/hand jitter and
             * damp the legs separately while seated in a moving vehicle. */
            float bone_blend=blend;
            if (bone>=RR_RIG_L_ARM_0_JNT && bone<=RR_RIG_R_ARMTWIST_JNT)
                bone_blend=(float)elapsed/((float)elapsed+6.0f);
            else if (p->inveh && bone>=RR_RIG_L_LEG_1_JNT && bone<=RR_RIG_R_FOOT_2_JNT)
                bone_blend=(float)elapsed/((float)elapsed+6.0f);
            smoothed[3] += dx;
            smoothed[7] += dy;
            smoothed[11] += dz;
            /* Fast animation changes must follow the body instead of leaving
               a filtered sleeve/hand behind. Tiny motion still gets damping. */
            float residual=0;
            for (int row=0;row<3;++row) {
                float translation=live[row*4+3]-smoothed[row*4+3];
                residual+=translation*translation;
                for(int col=0;col<3;++col){
                    float rotation=live[row*4+col]-smoothed[row*4+col];
                    residual+=rotation*rotation*.01f;
                }
            }
            float response=fminf(1.0f,sqrtf(residual)/.08f);
            bone_blend+=(1.0f-bone_blend)*response;
            for (int component = 0; component < 12; ++component)
                smoothed[component] += (live[component] - smoothed[component]) * bone_blend;
        }
    }
    /* Project markers from the same filtered world pose as the mesh. Keep
       camera motion immediate by applying this before screen projection. */
    for (int i = 0; i < RR_MAX_BONES + 2; ++i) {
        if (p->full_rig && i>=2) {
            int bone=i-2;
            if(!isfinite(p->bone[bone][0]) || !isfinite(p->bone[bone][1]) || !isfinite(p->bone[bone][2])) {
                previous->anchors[i]=(RR_V3){NAN,NAN,NAN};continue;
            }
            const float* m=previous->skin[bone];
            const float* a=rr_cham_bones[bone].anchor;
            previous->anchors[i]=(RR_V3){
                m[0]*a[0]+m[1]*a[1]+m[2]*a[2]+m[3],
                m[4]*a[0]+m[5]*a[1]+m[6]*a[2]+m[7],
                m[8]*a[0]+m[9]*a[1]+m[10]*a[2]+m[11]};
            continue;
        }
        RR_V3 live;
        if (i == 0) live = p->pos;
        else if (i == 1) live = p->head;
        else memcpy(&live, p->bone[i - 2], sizeof(live));
        RR_V3* anchor = &previous->anchors[i];
        if (reset) *anchor = live;
        else {
            anchor->x += dx + (live.x - anchor->x - dx) * blend;
            anchor->y += dy + (live.y - anchor->y - dy) * blend;
            anchor->z += dz + (live.z - anchor->z - dz) * blend;
        }
    }
    previous->object = p->addr;
    previous->id = p->id;
    previous->rig = p->cham_rig;
    previous->sampled_at = p->cham_sample_at;
    previous->crouch = p->crouch;
    previous->dead = p->dead;
    previous->inveh = p->inveh;
    previous->full_rig = p->full_rig;
    previous->root = root;
    return previous;
}


/* Render the offline shared game mesh, skinned to this character's live rig.
 * Clothing and body variations may differ from this shared reference mesh. */
typedef struct {unsigned char a,b;float t;} RR_MESH_VIS_BIND;
static const RR_MESH_VIS_BIND* mesh_visibility_bindings(void){
    static RR_MESH_VIS_BIND bindings[RR_CHAM_VERTICES];static int ready;
    if(ready)return bindings;
    for(int i=0;i<RR_CHAM_VERTICES;++i){
        const RR_CHAM_VERTEX* v=&rr_cham_vertices[i];RR_V3 point={0,0,0};
        /* Match the exported rest skin, including the small facial bind
           adjustments, before assigning vertices to the display graph. */
        for(int k=0;k<4;++k)if(v->weight[k]>.0001f&&v->bone[k]<RR_CHAM_BONES){
            const float* m=rr_cham_bones[v->bone[k]].rest_skin;float w=v->weight[k];
            point.x+=w*(m[0]*v->p[0]+m[1]*v->p[1]+m[2]*v->p[2]+m[3]);
            point.y+=w*(m[4]*v->p[0]+m[5]*v->p[1]+m[6]*v->p[2]+m[7]);
            point.z+=w*(m[8]*v->p[0]+m[9]*v->p[1]+m[10]*v->p[2]+m[11]);
        }
        float best=1e30f;
        for(int j=0;j<RR_BODY_LINK_COUNT;++j){
            int a=rr_body_links[j][0],b=rr_body_links[j][1];
            const float* x=rr_cham_bones[a].joint;const float* y=rr_cham_bones[b].joint;
            float dx=y[0]-x[0],dy=y[1]-x[1],dz=y[2]-x[2];
            if(b==RR_RIG_M_HEAD_2_JNT){dx*=.35f;dy*=.35f;dz*=.35f;}
            float length2=dx*dx+dy*dy+dz*dz;if(length2<.000004f)continue;
            float t=fmaxf(0,fminf(1,((point.x-x[0])*dx+(point.y-x[1])*dy+(point.z-x[2])*dz)/length2));
            float ex=point.x-x[0]-t*dx,ey=point.y-x[1]-t*dy,ez=point.z-x[2]-t*dz;
            float distance2=ex*ex+ey*ey+ez*ez;
            if(distance2<best){best=distance2;bindings[i]=(RR_MESH_VIS_BIND){(unsigned char)a,(unsigned char)b,t};}
        }
    }
    ready=1;return bindings;
}
static int mesh_highlight(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh, RGBA color) {
    if (!p->cham_valid) return 0;
    color=player_body_color(p,color);
    const float (*skin)[12] = p->cham_skin;
    if (p->cham_rig && p->cham_sample_at) skin = cham_visual_pose(p)->skin;
    float points[RR_CHAM_VERTICES*2];
    RR_V3 positions[RR_CHAM_VERTICES];
    for (int i=0;i<RR_CHAM_VERTICES;++i) {
        const RR_CHAM_VERTEX* v=&rr_cham_vertices[i]; RR_V3 world={0,0,0}; float total=0;
        for (int k=0;k<4;++k) {
            float w=v->weight[k]; int bone=v->bone[k];
            if (w<=0.0001f || bone>=RR_CHAM_BONES) continue;
            const float* m=skin[bone];
            world.x+=w*(m[0]*v->p[0]+m[1]*v->p[1]+m[2]*v->p[2]+m[3]);
            world.y+=w*(m[4]*v->p[0]+m[5]*v->p[1]+m[6]*v->p[2]+m[7]);
            world.z+=w*(m[8]*v->p[0]+m[9]*v->p[1]+m[10]*v->p[2]+m[11]);
            total+=w;
        }
        positions[i].x=positions[i].y=positions[i].z=NAN;
        if (total<0.9f || total>1.1f || !isfinite(world.x) || !isfinite(world.y) || !isfinite(world.z)) continue;
        float dx=world.x-p->pos.x,dy=world.y-p->pos.y,dz=world.z-p->pos.z;
        if (dx*dx+dy*dy+dz*dz>36.0f) continue;
        positions[i]=world;
    }
    game_w2s_many(cam,positions,RR_CHAM_VERTICES,vw,vh,points);
    color=(color&0x00FFFFFFu)|0x66000000u;
    if(br_get()->visibility_colors){
        RGBA colors[RR_CHAM_VERTICES];
        RGBA palette[3];for(int i=0;i<3;++i)palette[i]=player_part_color(p,i,color);
        const RR_MESH_VIS_BIND* bindings=mesh_visibility_bindings();
        for(int i=0;i<RR_CHAM_VERTICES;++i){
            const RR_MESH_VIS_BIND* bind=&bindings[i];
            colors[i]=limb_color_palette(p,bind->a,bind->b,bind->t,palette);
        }
        return r_fill_player_triangles_colors(points,RR_CHAM_VERTICES,rr_cham_triangles,RR_CHAM_TRIANGLES,colors)>0;
    }
    return r_fill_player_triangles(points,RR_CHAM_VERTICES,rr_cham_triangles,RR_CHAM_TRIANGLES,color)>0;
}

typedef struct { float ax, ay, bx, by; RGBA color; } RR_SKELETON_LINE;
#define RR_SKELETON_LINE_CAPACITY (RR_MAX_BONES*4)
static int skeleton_line(RR_SKELETON_LINE* lines, int count, const RR_V3* a, const RR_V3* b,
                         float ax, float ay, float bx, float by, int vw, int vh) {
    float dx=b->x-a->x, dy=b->y-a->y, dz=b->z-a->z;
    float length2=dx*dx+dy*dy+dz*dz;
    if (!isfinite(length2) || length2 < 0.000004f || length2 > 1.5625f ||
        !isfinite(ax) || !isfinite(ay) || !isfinite(bx) || !isfinite(by)) return count;
    if (fmaxf(ax,bx)<-4 || fmaxf(ay,by)<-4 || fminf(ax,bx)>vw+4 || fminf(ay,by)>vh+4) return count;
    if ((bx-ax)*(bx-ax)+(by-ay)*(by-ay)<0.25f) return count;
    if (count<RR_SKELETON_LINE_CAPACITY) lines[count++]=(RR_SKELETON_LINE){ax,ay,bx,by,0};
    return count;
}
static int skeleton_limb(RR_SKELETON_LINE* lines,int count,const RR_PLAYER* p,int a,int b,
    const RR_V3* world,const float* xy,int vw,int vh,RGBA base){
    RR_V3 start=world[a],end=world[b];float ax=xy[a*2],ay=xy[a*2+1],bx=xy[b*2],by=xy[b*2+1];
    /* Validate the entire anatomical edge before splitting it. */
    int original=count;count=skeleton_line(lines,count,&start,&end,ax,ay,bx,by,vw,vh);
    if(count==original||!br_get()->visibility_colors)return count;
    float screen2=(bx-ax)*(bx-ax)+(by-ay)*(by-ay);
    RGBA first=limb_color(p,a,b,0,base),mid=limb_color(p,a,b,.5f,base),last=limb_color(p,a,b,1,base);
    if((first==mid&&mid==last)||screen2<16){lines[original].color=mid;return count;}
    count=original;
    for(int j=0;j<4;++j){
        float u=j*.25f,v=(j+1)*.25f;
        RR_V3 x={start.x+(end.x-start.x)*u,start.y+(end.y-start.y)*u,start.z+(end.z-start.z)*u};
        RR_V3 y={start.x+(end.x-start.x)*v,start.y+(end.y-start.y)*v,start.z+(end.z-start.z)*v};
        int before=count;
        count=skeleton_line(lines,count,&x,&y,ax+(bx-ax)*u,ay+(by-ay)*u,ax+(bx-ax)*v,ay+(by-ay)*v,vw,vh);
        if(count>before)lines[before].color=limb_color(p,a,b,(u+v)*.5f,base);
    }
    return count;
}
static void skeleton_strokes(const RR_SKELETON_LINE* lines, int count, RGBA color, float width) {
    width=fmaxf(1.25f,fminf(width,2.0f));
    RGBA outline=RARGB(RA(color)*210/255,8,10,14);
    /* Complete the outline pass first so neighbouring joints do not cut dark
       gaps into the foreground lines drawn earlier in the same skeleton. */
    for (int pass=0;pass<2;++pass) {
        float thickness=pass ? width : width+1.75f;
        for (int i=0;i<count;++i){
            RGBA stroke=pass?(lines[i].color?lines[i].color:color):outline;
            r_line_c(lines[i].ax,lines[i].ay,lines[i].bx,lines[i].by,stroke,thickness);
        }
    }
}

/* Use the anatomical display graph, not every renderer-parent link. Facial,
   finger, twist and attachment bones remain available to animated chams. */
static void draw_full_skeleton(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh, RGBA color, float width) {
    color=player_body_color(p,color);
    RR_V3 world[RR_CHAM_BONES]; float xy[RR_CHAM_BONES*2];
    RR_SKELETON_LINE lines[RR_MAX_BONES*4]; int count=0;
    memcpy(world,p->bone,sizeof(world));
    /* The second head joint is a crown reference for skinning. Display only
       the lower part of that segment so the skeleton stops inside the skull. */
    const RR_V3 head_base=world[RR_RIG_M_HEAD_1_JNT];
    RR_V3* head_tip=&world[RR_RIG_M_HEAD_2_JNT];
    head_tip->x=head_base.x+(head_tip->x-head_base.x)*0.35f;
    head_tip->y=head_base.y+(head_tip->y-head_base.y)*0.35f;
    head_tip->z=head_base.z+(head_tip->z-head_base.z)*0.35f;
    game_w2s_many(cam,world,RR_CHAM_BONES,vw,vh,xy);
    for (int i=0;i<RR_BODY_LINK_COUNT;++i) {
        int a=rr_body_links[i][0],b=rr_body_links[i][1];
        count=skeleton_limb(lines,count,p,a,b,world,xy,vw,vh,color);
    }
    skeleton_strokes(lines,count,color,width);
}
static void draw_chain_skeleton(const RR_PLAYER* p,const RR_CAMERA* cam,int vw,int vh,RGBA color,float width) {
    color=player_body_color(p,color);
    RR_SKELETON_LINE lines[RR_MAX_BONES*4];int count=0;
    int bones=p->nbones<RR_MAX_BONES ? p->nbones : RR_MAX_BONES;
    if(bones<2)return;
    RR_V3 world[RR_MAX_BONES];float xy[RR_MAX_BONES*2];
    memcpy(world,p->bone,bones*sizeof(*world));
    game_w2s_many(cam,world,bones,vw,vh,xy);
    for(int i=0;i+1<bones;++i)
        count=skeleton_limb(lines,count,p,i,i+1,world,xy,vw,vh,color);
    skeleton_strokes(lines,count,color,width);
}

/* Build short labels without variadic formatting in the draw loop. */
static void fmt_num(char* out, size_t n, unsigned v, const char* suffix) {
    char tmp[16];
    int k = 0;
    size_t o = 0;
    if (!n) return;
    do { tmp[k++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && k < 15);
    while (k > 0 && o + 1 < n) out[o++] = tmp[--k];
    while (suffix && *suffix && o + 1 < n) out[o++] = *suffix++;
    out[o] = 0;
}
static void fmt_copy(char* out, size_t n, const char* a, const char* b) {
    size_t o = 0;
    if (!n) return;
    if (a) while (*a && o + 1 < n) out[o++] = *a++;
    if (b) while (*b && o + 1 < n) out[o++] = *b++;
    out[o] = 0;
}

static int world_marker_visible(const RR_PLAYER* p, const BR_Config* b) {
    if((p->is_loot==1||p->is_loot==2)&&b->cargo_esp&&p->dist<=b->cargo_distance&&rr_item_matches(b,p->loot_rarity,p->loot_type_key))return 0;
    return ((p->is_loot == 1 && b->show_loot) || (p->is_loot == 2 && b->show_loot_nodes))
               ? br_loot_rarity_visible(b, p->loot_rarity)
               : (p->is_loot == 3 && b->show_containers) ||
           (p->is_loot == 4 && b->show_doors) ||
           (p->is_loot == 5 && b->show_dropped_loot) ||
           (p->is_loot == 6 && b->show_vehicle_loot);
}

#include "rr_cargo_filter.h"
static int cargo_bag_visible(const RR_CARGO_BAG* marker,const RR_CAMERA* view,const BR_Config* cfg,float* distance){
    int enabled=(marker->kind==RR_WORLD_CARGO||marker->kind==RR_WORLD_ITEM)?cfg->cargo_esp:marker->kind==RR_WORLD_BAG?cfg->show_dropped_loot:0;
    if(!enabled||(marker->kind==RR_WORLD_CARGO&&!rr_cargo_matches(cfg,marker->rarity,marker->type_key)))return 0;
    if(marker->kind==RR_WORLD_ITEM&&!rr_item_matches(cfg,marker->rarity,marker->type_key))return 0;
    RR_V3 delta={marker->pos.x-view->pos.x,marker->pos.y-view->pos.y,marker->pos.z-view->pos.z};
    *distance=sqrtf(delta.x*delta.x+delta.y*delta.y+delta.z*delta.z);
    return isfinite(*distance)&&*distance<=(marker->kind==RR_WORLD_BAG?cfg->bag_distance:cfg->cargo_distance);
}

static void draw_radar(const RR_PLAYER* arr, int n, const RR_CAMERA* cam,
                       int vw, int vh, const BR_Config* b) {
    const RR_PLAYER* local = NULL;
    for (int i = 0; i < n; ++i) {
        if (arr[i].valid && arr[i].local == RR_LOCAL_CONFIRMED) {
            local = &arr[i];
            break;
        }
    }
    /* Match the centre of ROB RUN's top-left minimap at 1920x1080; scale the
     * HUD coordinates with height so the overlay follows the game client. */
    float width = fminf((float)vh * (210.0f / 1080.0f), (float)vw * .25f);
    float height = fminf((float)vh * (180.0f / 1080.0f), (float)vw * .25f);
    if (!local || width < 70.0f || height < 70.0f || b->radar_range <= 0) return;
    float fx = cam->fwd.x, fz = cam->fwd.z;
    float length = hypotf(fx, fz);
    if (!(length > 0.01f) || !isfinite(length)) {
        fx = sinf(local->rot_yaw);
        fz = cosf(local->rot_yaw);
    } else {
        fx /= length;
        fz /= length;
    }
    float cx = (float)vh * (148.0f / 1080.0f);
    float cy = (float)vh * (130.0f / 1080.0f);
    float left = cx - width * .5f, top = cy - height * .5f;
    float plot_x = width * .5f - 6.0f, plot_y = height * .5f - 6.0f;
    float range = (float)b->radar_range;
    /* The transparent centre leaves the game's map and icons visible. */
    r_rect(left, top, width, height, RARGB(180, 230, 224, 245), 1.0f);

    for (int i = 0; i < n; ++i) {
        const RR_PLAYER* p = &arr[i];
        if (!p->valid || p->local) continue;
        if (p->is_vehicle && (!b->radar_world || !b->show_vehicle_markers)) continue;
        if (p->is_loot) {
            if (!b->radar_world || !world_marker_visible(p, b)) continue;
        } else if (!p->is_vehicle && !rr_relationship_allowed(p->relationships, b->show_clan, b->show_police)) continue;
        float dx = p->pos.x - local->pos.x, dz = p->pos.z - local->pos.z;
        float lateral=dx*fz-dz*fx, forward=dx*fx+dz*fz;
        if (!(fabsf(lateral)<=range && fabsf(forward)<=range)) continue;
        float x = cx + lateral*(plot_x/range), y = cy - forward*(plot_y/range);
        if (p->is_vehicle) {
            r_fill_ellipse(x, y, 2.8f, 2.8f, RRGB(255, 214, 110));
            continue;
        }
        if (p->is_loot) {
            RGBA color = p->is_loot == 1 ? RRGB(235, 235, 235) :
                         p->is_loot == 2 ? RRGB(201, 155, 255) :
                         p->is_loot == 3 ? RRGB(255, 190, 92) :
                         p->is_loot == 4 ? RRGB(200, 200, 200) :
                         p->is_loot == 5 ? RRGB(111, 232, 145) : RRGB(105, 178, 255);
            r_fill_ellipse(x, y, 2.3f, 2.3f, color);
            continue;
        }
        RGBA color = player_color(p);
        if (p->dead) r_ellipse(x, y, 3.0f, 3.0f, color, 1.0f);
        else {
            r_fill_ellipse(x, y, 4.5f, 4.5f, RRGB(16, 11, 25));
            r_fill_ellipse(x, y, 3.1f, 3.1f, color);
        }
    }
    if(b->radar_world&&(b->cargo_esp||b->show_dropped_loot)){
        RR_CARGO_BAG markers[RR_MAX_CARGO_BAGS];int count=game_cargo_bags(markers,RR_MAX_CARGO_BAGS);
        for(int i=0;i<count&&i<RR_MAX_CARGO_BAGS;++i){
            float distance;if(!cargo_bag_visible(markers+i,cam,b,&distance))continue;
            float dx=markers[i].pos.x-local->pos.x,dz=markers[i].pos.z-local->pos.z;
            float lateral=dx*fz-dz*fx,forward=dx*fx+dz*fz;
            if(!(fabsf(lateral)<=range&&fabsf(forward)<=range))continue;
            RGBA color=markers[i].kind==RR_WORLD_CARGO?RRGB(255,190,92):RRGB(111,232,145);
            r_fill_ellipse(cx+lateral*(plot_x/range),cy-forward*(plot_y/range),2.3f,2.3f,color);
        }
        count=game_item_markers(markers,RR_MAX_CARGO_BAGS);
        for(int i=0;i<count&&i<RR_MAX_CARGO_BAGS;++i){float distance;if(!cargo_bag_visible(markers+i,cam,b,&distance))continue;float dx=markers[i].pos.x-local->pos.x,dz=markers[i].pos.z-local->pos.z,lateral=dx*fz-dz*fx,forward=dx*fx+dz*fz;if(fabsf(lateral)>range||fabsf(forward)>range)continue;r_fill_ellipse(cx+lateral*(plot_x/range),cy-forward*(plot_y/range),2.3f,2.3f,RRGB(201,155,255));}
    }
}

static const RR_VEHICLE_MESH* vehicle_mesh(const RR_PLAYER* p) {
    char key[RR_NAME_MAX];
    size_t length = 0;
    for (const unsigned char* c = (const unsigned char*)p->name; *c && length < sizeof(key) - 1; ++c) {
        if (isalnum(*c)) key[length++] = (char)tolower(*c);
    }
    key[length] = '\0';
    for (size_t i = 0; i < sizeof(rr_vehicle_meshes) / sizeof(rr_vehicle_meshes[0]); ++i) {
        const RR_VEHICLE_MESH* mesh = &rr_vehicle_meshes[i];
        if (strstr(key, mesh->name)) return mesh;
    }
    return NULL;
}

static void draw_vehicle_cham(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh) {
    const RR_VEHICLE_MESH* mesh = vehicle_mesh(p);
    if (!mesh) return;
    RR_VEHICLE_MESH selected = *mesh;
    mesh = &selected;
    RR_V3 positions[RR_VEHICLE_MESH_MAX_VERTICES];
    float projected[2 * RR_VEHICLE_MESH_MAX_VERTICES];
    const float* pose = p->vehicle_pose;
    for (int i = 0; i < mesh->vertices; ++i) {
        const short* v = mesh->positions + 3 * i;
        float x = v[0] * 0.001f, y = v[1] * 0.001f, z = v[2] * 0.001f;
        positions[i] = (RR_V3){
            pose[0] * x + pose[1] * y + pose[2] * z + pose[3],
            pose[4] * x + pose[5] * y + pose[6] * z + pose[7],
            pose[8] * x + pose[9] * y + pose[10] * z + pose[11]
        };
    }
    game_w2s_many(cam, positions, mesh->vertices, vw, vh, projected);
    float left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
    for (int i = 0; i < mesh->vertices; ++i) {
        float x = projected[2 * i], y = projected[2 * i + 1];
        if (!isfinite(x) || !isfinite(y)) continue;
        left = fminf(left, x); right = fmaxf(right, x);
        top = fminf(top, y); bottom = fmaxf(bottom, y);
    }
    if (right < 0 || bottom < 0 || left > vw || top > vh || right - left < 2.0f || bottom - top < 2.0f) return;
    /* Screen size, rather than distance, preserves detail with zoom and
       resolution changes. The distant mesh already has round tyres. */
    if (mesh->close_positions && fmaxf(right-left,bottom-top) > 240.0f) {
        selected.positions = selected.close_positions;
        selected.triangles = selected.close_triangles;
        selected.vertices = selected.close_vertices;
        selected.faces = selected.close_faces;
        for (int i = 0; i < mesh->vertices; ++i) {
            const short* v = mesh->positions + 3 * i;
            float x=v[0]*0.001f, y=v[1]*0.001f, z=v[2]*0.001f;
            positions[i] = (RR_V3){
                pose[0]*x+pose[1]*y+pose[2]*z+pose[3],
                pose[4]*x+pose[5]*y+pose[6]*z+pose[7],
                pose[8]*x+pose[9]*y+pose[10]*z+pose[11]
            };
        }
        game_w2s_many(cam,positions,mesh->vertices,vw,vh,projected);
    }
    /* A single translucent amber identifies the vehicle independently of the
     * role colors used for its occupants. */
    RGBA color = RARGB(80, 255, 181, 65);
    r_fill_triangles(projected, mesh->vertices, mesh->triangles, mesh->faces, color);
}

static void draw_loot(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh) {
    static const char* const rarity_names[] = { "", "Common", "Uncommon", "Rare", "Epic", "Legendary", "Exotic" };
    static const RGBA rarity_colors[] = {
        RRGB(230, 230, 230), RRGB(230, 230, 230), RRGB(111, 232, 145), RRGB(105, 178, 255),
        RRGB(211, 155, 255), RRGB(255, 190, 92), RRGB(255, 113, 149)
    };
    float x, y;
    if (!game_w2s(cam, &p->pos, vw, vh, &x, &y)) return;
    int rarity = p->loot_rarity >= 1 && p->loot_rarity <= 6 ? p->loot_rarity : 0;
    const char* name = p->name[0] ? p->name : "Loot";
    const char* prefix = p->is_loot == 2 ? "Node: " : "";
    char label[RR_NAME_MAX + 48];
    snprintf(label, sizeof(label), "%s%s%s%s (%.0f m)", prefix, name,
             rarity ? " / " : "", rarity_names[rarity], p->dist);
    RGBA color = rarity_colors[rarity];
    if (p->is_loot == 2) r_ellipse(x, y, 4.0f, 4.0f, color, 1.5f);
    else r_fill_ellipse(x, y, 4.0f, 4.0f, color);
    gpu_font(12.0f);
    r_text(x, y + 6.0f, label, color, RT_CENTER | RT_OUTLINE);
}

static RR_V3 world_item_point(const float* m,RR_V3 v){return (RR_V3){m[0]*v.x+m[1]*v.y+m[2]*v.z+m[3],m[4]*v.x+m[5]*v.y+m[6]*v.z+m[7],m[8]*v.x+m[9]*v.y+m[10]*v.z+m[11]};}
static int world_item_bounds(const RR_WORLD_SHAPE* shape,const RR_CAMERA* view,int width,int height,float* bounds){
    bounds[0]=bounds[1]=INFINITY;bounds[2]=bounds[3]=-INFINITY;int points=0;if(shape->parts<1||shape->parts>RR_WORLD_SHAPE_PARTS)return 0;
    for(int p=0;p<shape->parts;++p){RR_WORLD_MESH mesh;if(!rr_wm_get(shape->part[p].mesh,&mesh))continue;
        for(int k=0;k<8;++k){RR_V3 v={k&1?mesh.high[0]:mesh.low[0],k&2?mesh.high[1]:mesh.low[1],k&4?mesh.high[2]:mesh.low[2]};v=world_item_point(shape->part[p].pose,v);float x,y;if(!game_w2s(view,&v,width,height,&x,&y))continue;bounds[0]=fminf(bounds[0],x);bounds[1]=fminf(bounds[1],y);bounds[2]=fmaxf(bounds[2],x);bounds[3]=fmaxf(bounds[3],y);++points;}
    }return points>=4&&bounds[2]>bounds[0]&&bounds[3]>bounds[1]&&bounds[2]-bounds[0]<width*2&&bounds[3]-bounds[1]<height*2;
}
static void world_item_label(float x,float y,const char* text,RGBA color,float size,int background){
    gpu_font(size);if(background){float width=r_text_width(text),height=r_text_height();r_fill(x-width*.5f-3,y-1,width+6,height+2,RARGB(background*255/100,0,0,0));}r_text(x,y,text,color,RT_CENTER|RT_OUTLINE);
}
static void draw_selected_marker(const RR_CARGO_BAG* marker,const RR_CAMERA* view,int width,int height,float distance,unsigned* budget){
    BR_Config* c=br_get();float x,y;if(!game_w2s(view,&marker->pos,width,height,&x,&y))return;int cargo=marker->kind==RR_WORLD_CARGO,index=cargo?rr_cargo_catalog_index(marker->type_key):rr_item_catalog_index(marker->type_key);
    const char* name=marker->name;if(index>=0)name=cargo?rr_cargo_catalog[index].title:rr_item_catalog[index].title;
    const RGBA tiers[]={RRGB(181,188,192),RRGB(201,207,210),RRGB(111,207,137),RRGB(95,167,244),RRGB(188,130,242),RRGB(255,194,88),RRGB(245,119,117)};
    RGBA color=c->cargo_rarity_color&&marker->rarity>=0&&marker->rarity<7?tiers[marker->rarity]:0xff000000u|(unsigned)c->cargo_color;
    float bounds[4];int box=world_item_bounds(&marker->shape,view,width,height,bounds);if(box){x=(bounds[0]+bounds[2])*.5f;y=bounds[3];}
    if(c->cargo_chams&&marker->shape.parts>0&&marker->shape.parts<=RR_WORLD_SHAPE_PARTS){
        static RR_V3 world[20000];static float xy[40000];for(int p=0;p<marker->shape.parts;++p){RR_WORLD_MESH mesh;const RR_WORLD_PART* part=marker->shape.part+p;if(!rr_wm_get(part->mesh,&mesh)||mesh.vertices>20000||mesh.triangles>*budget)continue;
            for(unsigned v=0;v<mesh.vertices;++v){RR_V3 local={mesh.position[v*3],mesh.position[v*3+1],mesh.position[v*3+2]};world[v]=world_item_point(part->pose,local);}game_w2s_many(view,world,(int)mesh.vertices,width,height,xy);
            r_fill_triangles(xy,(int)mesh.vertices,mesh.indices,(int)mesh.triangles,((unsigned)(c->cargo_cham_opacity*255/100)<<24)|(unsigned)c->cargo_cham_color);*budget-=mesh.triangles;
        }
    }
    if(c->cargo_boxes&&box){float bw=bounds[2]-bounds[0],bh=bounds[3]-bounds[1],line=(float)c->cargo_line_width;
        if(c->cargo_box_fill)r_fill(bounds[0],bounds[1],bw,bh,((unsigned)(c->cargo_box_fill*255/100)<<24)|(color&0xffffffu));
        if(c->cargo_box_style)r_rect(bounds[0],bounds[1],bw,bh,color,line);else for(int k=0;k<4;++k){float ax=k&1?bounds[2]:bounds[0],ay=k&2?bounds[3]:bounds[1],dx=k&1?-1.f:1.f,dy=k&2?-1.f:1.f;r_line_c(ax,ay,ax+dx*bw*.24f,ay,color,line);r_line_c(ax,ay,ax,ay+dy*bh*.24f,color,line);}
    }
    float scale=c->cargo_text_scale*.01f;if(c->cargo_names){gpu_font(12*scale);float top=box?bounds[1]-r_text_height()-4:y+8;world_item_label(x,top,name,0xff000000u|(unsigned)c->cargo_name_color,12*scale,c->cargo_text_bg);if(!box)y=top+r_text_height();}
    float next=y+5;if(c->cargo_distances){char text[24];snprintf(text,sizeof(text),"%.0f m",distance);world_item_label(x,next,text,0xff000000u|(unsigned)c->cargo_distance_color,11*scale,c->cargo_text_bg);next+=r_text_height()+3;}
    if(c->cargo_icons&&index>=0){float size=36*c->cargo_icon_scale*.01f;r_world_icon(cargo,index,x-size*.5f,next,size,size*.65f,1.f);}
}
static void draw_cargo_bags(const RR_CAMERA* view,int width,int height){
    BR_Config* cfg=br_get();if(!view||!view->valid||(!cfg->cargo_esp&&!cfg->show_dropped_loot))return;
    static RR_CARGO_BAG markers[RR_MAX_CARGO_BAGS];int count=game_cargo_bags(markers,RR_MAX_CARGO_BAGS);unsigned budget=100000;
    for(int i=0;i<count&&i<RR_MAX_CARGO_BAGS;++i){
        const RR_CARGO_BAG* marker=markers+i;float distance,x,y;
        if(!cargo_bag_visible(marker,view,cfg,&distance)||!game_w2s(view,&marker->pos,width,height,&x,&y))continue;
        int cargo=marker->kind==RR_WORLD_CARGO;RGBA color=cargo?RRGB(255,190,92):RRGB(111,232,145);
        if(cargo){draw_selected_marker(marker,view,width,height,distance,&budget);continue;}
        r_fill(x-5,y-4,10,9,RARGB(185,12,17,22));r_rect(x-5,y-4,10,9,color,1.2f);
        if(cargo){r_line_c(x-5,y-4,x+5,y+5,color,1.f);r_line_c(x+5,y-4,x-5,y+5,color,1.f);}
        else r_rect(x-2,y-7,4,3,color,1.2f);
        char label[112];snprintf(label,sizeof(label),"%s%s%s (%.0f m)",cargo?"Cargo":"Bag",
            cargo&&marker->name[0]?": ":"",cargo?marker->name:"",distance);
        gpu_font(12.f);r_text(x,y+9,label,color,RT_CENTER|RT_OUTLINE);
    }
    count=game_item_markers(markers,RR_MAX_CARGO_BAGS);for(int i=0;i<count;++i){const RR_CARGO_BAG* marker=markers+i;if(!cfg->cargo_esp||!rr_item_matches(cfg,marker->rarity,marker->type_key))continue;RR_V3 d={marker->pos.x-view->pos.x,marker->pos.y-view->pos.y,marker->pos.z-view->pos.z};float distance=sqrtf(d.x*d.x+d.y*d.y+d.z*d.z);if(isfinite(distance)&&distance<=cfg->cargo_distance)draw_selected_marker(marker,view,width,height,distance,&budget);}
}

static void draw_security_cameras(const RR_CAMERA* view,int width,int height){
    BR_Config* cfg=br_get();if(!cfg->camera_esp||!view||!view->valid)return;
    static RR_SECURITY_CAMERA cameras[RR_MAX_SECURITY_CAMERAS];
    int count=game_security_cameras(cameras,RR_MAX_SECURITY_CAMERAS);
    for(int i=0;i<count;++i){
        const RR_SECURITY_CAMERA* c=cameras+i;
        if(cfg->camera_skip_broken&&c->broken==1)continue;
        RR_V3 delta={c->pos.x-view->pos.x,c->pos.y-view->pos.y,c->pos.z-view->pos.z};
        float distance=sqrtf(rr_camera_dot(delta,delta));
        if(!isfinite(distance)||distance>cfg->camera_distance)continue;
        RGBA color=c->broken==1?RRGB(145,150,158):c->broken<0?RRGB(245,196,111):RRGB(105,208,255);
        if(cfg->camera_zones&&c->broken==0&&distance<=cfg->camera_zone_distance){
            RGBA edge=RARGB(105,105,208,255);
            for(int j=0;j<c->zones&&j<RR_MAX_CAMERA_ZONES;++j){
                RR_V3 corners[8];if(!rr_camera_zone_corners(c->zone+j,corners))continue;
                for(int v=0;v<8;++v)for(int axis=1;axis<=4;axis*=2)if(!(v&axis)){
                    float xy[4];if(rr_camera_segment(view,corners[v],corners[v|axis],width,height,xy))
                        r_line_c(xy[0],xy[1],xy[2],xy[3],edge,1.f);
                }
            }
        }
        float x,y;if(!game_w2s(view,&c->pos,width,height,&x,&y))continue;
        /* Compact outlined CCTV glyph, drawn independently of player budgets. */
        r_fill(x-6,y-4,10,8,RARGB(185,12,17,22));r_rect(x-6,y-4,10,8,color,1.3f);
        float lens[]={x+4,y-2,x+8,y-4,x+8,y+4,x+4,y+2};r_polyline(lens,4,color,1.3f);
        char label[64];snprintf(label,sizeof(label),"%s (%.0f m)",c->broken==1?"Broken camera":"Camera",distance);
        gpu_font(12.f);r_text(x,y+8,label,color,RT_CENTER|RT_OUTLINE);
    }
}

static void draw_alarm_boxes(const RR_CAMERA* view,int width,int height){
    BR_Config* cfg=br_get();if(!cfg->alarm_esp||!view||!view->valid)return;
    static RR_ALARM_BOX boxes[RR_MAX_ALARM_BOXES];
    int count=game_alarm_boxes(boxes,RR_MAX_ALARM_BOXES);
    for(int i=0;i<count;++i){
        const RR_ALARM_BOX* box=boxes+i;
        RR_V3 delta={box->pos.x-view->pos.x,box->pos.y-view->pos.y,box->pos.z-view->pos.z};
        float distance=sqrtf(rr_camera_dot(delta,delta)),x,y;
        if(!isfinite(distance)||distance>cfg->alarm_distance||!game_w2s(view,&box->pos,width,height,&x,&y))continue;
        RGBA color=box->hacked==1?RRGB(145,150,158):box->hacked<0?RRGB(235,211,150):RRGB(255,183,80);
        r_fill(x-5,y-6,10,12,RARGB(185,12,17,22));r_rect(x-5,y-6,10,12,color,1.3f);
        r_fill_ellipse(x,y-2,1.4f,1.4f,color);r_fill(x-2,y+2,4,1,color);
        char label[64];snprintf(label,sizeof(label),"%s (%.0f m)",box->hacked==1?"Hacked alarm box":"Alarm box",distance);
        gpu_font(12.f);r_text(x,y+9,label,color,RT_CENTER|RT_OUTLINE);
    }
}

void draw_esp(const RR_PLAYER* arr, int n, const RR_CAMERA* cam, int vw, int vh) {
    BR_Config* b = br_get();
    b->telem_cham_n=b->cham_native?b->telem_material_renderers:0;
    if (!b->enabled) return;
    /* The screen-space FOV circle does not depend on a player or camera. */
    if (!arr || !cam || !cam->valid || n < 0) n = 0;

    float line_w = (float)(b->line_w < 1 ? 1 : (b->line_w > 4 ? 4 : b->line_w));
    float skel_line_w = (float)(b->skel_line_w < 1 ? 1 : (b->skel_line_w > 4 ? 4 : b->skel_line_w));
    if (vw < 16 || vh < 16) return;
    if (n>RR_MAX_PLAYERS) n=RR_MAX_PLAYERS;
    draw_security_cameras(cam,vw,vh);
    draw_alarm_boxes(cam,vw,vh);
    draw_cargo_bags(cam,vw,vh);
    /* Cargo must reach the GPU even with an empty player roster or player
       chams disabled; that later pass is not responsible for world meshes. */
    gpu_mesh_flush();

    if (!b->cham_native && (b->cham_on || b->vehicle_chams) && n>0) {
        /* Always put vehicles behind player chams, regardless of roster order. */
        if (b->vehicle_chams) for (int i=0;i<n;++i) {
            const RR_PLAYER* p=&arr[i];
            if (!p->valid || !p->is_vehicle || !p->vehicle_cham_valid ||
                (b->max_distance>0 && p->dist>(float)b->max_distance/100.0f)) continue;
            draw_vehicle_cham(p, cam, vw, vh);
        }
        gpu_mesh_flush();
        int order[RR_MAX_PLAYERS],ordered=0;
        for (int i=0;i<n;++i) {
            const RR_PLAYER* p=&arr[i];
            if (!p->valid || (p->local && !b->show_self) || p->is_loot ||
                (b->max_distance>0 && p->dist>(float)b->max_distance/100.0f)) continue;
            if (p->is_vehicle) continue;
            if (!b->cham_on || !p->cham_valid) continue;
            if (!esp_player_allowed(p, b)) continue;
            if (!isfinite(p->dist)) continue;
            /* Draw the farthest silhouette first. Snapshot/dictionary order
               must never let a distant character cover a closer one. */
            int at=ordered;
            while(at>0 && arr[order[at-1]].dist<p->dist){order[at]=order[at-1];--at;}
            order[at]=i;++ordered;
        }
        for(int i=0;i<ordered;++i){
            const RR_PLAYER* p=&arr[order[i]];
            float fx,fy,hx,hy;
            if (!game_w2s(cam,&p->pos,vw,vh,&fx,&fy) && !game_w2s(cam,&p->head,vw,vh,&hx,&hy)) continue;
            if (mesh_highlight(p,cam,vw,vh,player_color(p))) {
                ++b->telem_cham_n;
            }
        }
        gpu_player_mesh_flush();
    }

    if (b->show_self) {
        const RR_PLAYER* self = NULL;
        for (int i = 0; i < n; ++i) if (arr[i].valid && arr[i].local) { self = &arr[i]; break; }
        gpu_font(12.0f);
        r_text(12.0f, 12.0f, !self ? "SELF: unavailable" :
               self->hidden_in_object ? "SELF: hiding object detected" : "SELF: no hiding object detected",
               RRGB(227, 215, 252), RT_LEFT | RT_OUTLINE);
    }
    int drawn = 0;
    for (int i = 0; i < n; i++) {
        /* Apply the player drawing budget while walking the mixed snapshot. */
        if (drawn >= RR_MAX_PLAYERS) continue;
        const RR_PLAYER* p = &arr[i];
        if (!p->valid || (p->local && !b->show_self)) continue;
        if (!rr_relationship_allowed(p->relationships, b->show_clan, b->show_police)) continue;
        /* Menu settings are stored in centimetres; positions use metres. */
        if (b->max_distance > 0 && p->dist > (float)b->max_distance / 100.0f) continue;

        if (p->is_loot) {
            int visible = (p->is_loot == 1 && b->show_loot) ||
                          (p->is_loot == 2 && b->show_loot_nodes) ||
                          world_marker_visible(p, b);
            if((p->is_loot==1||p->is_loot==2)&&b->cargo_esp&&p->dist<=b->cargo_distance&&rr_item_matches(b,p->loot_rarity,p->loot_type_key))visible=0;
            if (visible && (p->is_loot > 2 || br_loot_rarity_visible(b, p->loot_rarity)))
                draw_loot(p, cam, vw, vh);
            continue;
        }
        if (p->is_vehicle) {
            if (b->show_vehicle_markers) {
                float x, y;
                if (game_w2s(cam, &p->pos, vw, vh, &x, &y)) {
                    char label[RR_NAME_MAX + 32];
                    const char* name = p->name[0] ? p->name : (p->is_vehicle == 2 ? "Helicopter" : "Car");
                    if (b->show_vehicle_occupants && p->occupants_known)
                        snprintf(label, sizeof label, "%s [%d] (%.0f m)", name, p->occupants, p->dist);
                    else snprintf(label, sizeof label, "%s (%.0f m)", name, p->dist);
                    RGBA color = RRGB(255, 214, 110);
                    r_fill_ellipse(x, y, 4.0f, 4.0f, color);
                    gpu_font(12.0f); r_text(x, y + 6.0f, label, color, RT_CENTER | RT_OUTLINE);
                }
            }
            continue;
        }
        if (esp_ignore_player(p, b)) continue;

        RR_PLAYER visual;
        if (!b->cham_native && p->cham_valid && p->cham_rig && p->cham_sample_at && (!p->inveh || p->full_rig)) {
            const CHAM_VISUAL_POSE* pose = cham_visual_pose(p);
            visual = *p;
            visual.pos = pose->anchors[0];
            visual.head = pose->anchors[1];
            memcpy(visual.bone, &pose->anchors[2], sizeof(visual.bone));
            p = &visual;
        }

        float fx = NAN, fy = NAN, hx = NAN, hy = NAN;
        /* Without a usable rig, estimate a seated body at 1.45 m and widen the
         * box to match the vehicle marker.
         */
        RR_V3 top = p->head;
        /* Use the resolved head joint for seated players when available; the
         * fixed-height fallback can place the marker above the vehicle roof.
         */
        if (p->inveh && !p->mesh_bones) { top.x = p->pos.x; top.y = p->pos.y + 1.45f; top.z = p->pos.z; }
        int feet_ok = game_w2s(cam, &p->pos, vw, vh, &fx, &fy);
        int head_ok = game_w2s(cam, &top, vw, vh, &hx, &hy);
        if ((!feet_ok && !head_ok) || !isfinite(fx) || !isfinite(fy) || !isfinite(hx) || !isfinite(hy)) continue;

        float bh = fabsf(fy - hy);
        if (bh < 4.0f) bh = 4.0f;
        if (p->inveh && bh > 420.0f) bh = 420.0f;
        float bw = bh * (p->inveh ? 1.30f : 0.52f) + fabsf(hx - fx);
        float bx = (fx + hx) * 0.5f - bw * 0.5f;
        float by = fminf(hy, fy);
        if (bx < -200 || bx > vw + 200 || by < -200 || by > vh + 200) continue;

        RGBA col = player_color(p);
        /* Labels retain their configured hue for visible, occluded and unknown
         * players. Visibility palettes apply to body visuals only. */
        RGBA label_col = slot_color(player_color_slot(p));
        if (p->dead) {
            /* downed: dim, but still visible */
            int a = 255 * 60 / 100;
            col = (col & 0x00FFFFFFu) | ((uint32_t)a << 24);
        }


        if (b->show_box && (b->box_distance <= 0 || p->dist <= (float)b->box_distance / 100.0f)) {
            if(b->esp_box_fill>0)r_fill(bx,by,bw,bh,(col&0xFFFFFFu)|((unsigned)(RA(col)*b->esp_box_fill/100)<<24));
            if(b->esp_box_style==1)r_rect(bx,by,bw,bh,col,line_w);
            else corner_box(bx, by, bw, bh, col, line_w);
        }
        if (b->show_head) {
            /* Clamp the head-dot radius so nearby players do not produce oversized
             * markers.
             */
            float r = bw * 0.11f;
            if (r < 2.0f) r = 2.0f;
            if (r > 9.0f) r = 9.0f;
            if(b->esp_head_style==1)r_ellipse(hx,hy,r,r,col,line_w);
            else r_fill_ellipse(hx, hy, r, r, col);
        }
        if (b->show_skeleton && (!p->inveh || p->full_rig) && !p->hidden_in_object &&
            (b->skel_distance <= 0 || p->dist <= (float)b->skel_distance / 100.0f)) {
            if (p->full_rig && p->nbones == RR_CHAM_BONES) {
                draw_full_skeleton(p,cam,vw,vh,col,skel_line_w);
            } else if (p->nbones > 1) {
                draw_chain_skeleton(p,cam,vw,vh,col,skel_line_w);
            } else {
                /* no rig data yet: two-segment torso fallback */
                float mid = by + bh * 0.55f;
                RR_SKELETON_LINE lines[]={
                    {fx,by+bh*0.10f,fx,mid},{fx,mid,fx,by+bh},
                    {fx-bw*0.30f,mid,fx+bw*0.30f,mid}
                };
                RGBA fallback=br_get()->visibility_colors?player_part_color(p,RR_VIS_UNKNOWN,col):player_body_color(p,col);
                skeleton_strokes(lines,3,fallback,skel_line_w);
            }
        }
        /* Reserve rows only for text that is actually emitted. At long range
           a fixed 49-pixel status offset dwarfs the entire projected player. */
        float text_scale=b->esp_text_scale>0?b->esp_text_scale*.01f:1.f;
        float above=by-2.0f;
        if (b->show_name) {
            char label[RR_NAME_MAX];
            if (p->local) fmt_copy(label, sizeof(label), "YOU", 0);
            else if (p->name[0]) fmt_copy(label, sizeof(label), p->name, 0);
            else if (p->id) { label[0] = 0x23; fmt_num(label + 1, sizeof(label) - 1, (unsigned)p->id, 0); }
            else label[0] = 0;
            if (label[0]) {
                player_text(fx,label_above(&above,player_text_height(13*text_scale)),label,slot_color(6),RT_CENTER,13*text_scale);
            }
        }
        if (b->show_status && p->hidden_in_object) {
            player_text(fx,label_above(&above,player_text_height(12*text_scale)),p->hidden_in_object==2?"POSSIBLY HIDING":"HIDING",label_col,RT_CENTER,12*text_scale);
        }
        if (b->show_status && p->inveh) {
            char vbuf[32];
            if (p->veh[0]) fmt_copy(vbuf, sizeof(vbuf), "IN ", p->veh);
            else fmt_copy(vbuf, sizeof(vbuf), "IN VEHICLE", 0);
            player_text(fx,label_above(&above,player_text_height(12*text_scale)),vbuf,label_col,RT_CENTER,12*text_scale);
        }
        float label_y = by + bh + 2.0f;
        if (b->show_distance) {
            char buf[32];
            fmt_num(buf, sizeof(buf), (unsigned)(p->dist + 0.5f), " m");
            player_text(fx,label_y,buf,slot_color(8),RT_CENTER,11*text_scale);
            label_y += player_text_height(11*text_scale)+2;
        }
        if (b->show_weapon && p->weapon[0]) {
            RR_WEAPON_LAYOUT icon=rr_weapon_scale_layout(rr_weapon_layout(p->weapon,p->dist,vh),b->esp_weapon_scale>0?b->esp_weapon_scale:100);
            if(icon.icon>=0){
                RGBA tint=slot_color(7);
                unsigned alpha=(unsigned)lroundf((float)RA(tint)*icon.opacity);
                tint=(tint&0xFFFFFFu)|(alpha<<24);
                if(r_weapon_icon(icon.icon,fx-icon.width*.5f,label_y,icon.width,icon.height,tint))
                    label_y+=icon.height+icon.gap;
            }
        }
        if(b->show_health&&p->health>=0&&b->esp_health_style!=0){
            float fraction=fmaxf(0,fminf(1,p->health/100.f));
            r_fill(bx-7,by-1,4,bh+2,RARGB(210,8,12,15));
            if(fraction>0)r_fill(bx-6,by+bh*(1-fraction),2,bh*fraction,slot_color(BR_COLOR_HEALTH));
        }
        if (b->show_health && p->health >= 0 && b->esp_health_style!=1) {
            char health[32];
            snprintf(health, sizeof health, "HP: %d", p->health);
            player_text(fx,label_y,health,slot_color(BR_COLOR_HEALTH),RT_CENTER,11*text_scale);
            label_y += player_text_height(11*text_scale)+2;
        }
        if (b->show_status && b->show_crouch && p->crouch == 1) {
            player_text(fx,label_y,"CROUCHING",slot_color(6),RT_CENTER,10*text_scale);
            label_y += player_text_height(10*text_scale)+2;
        }
        if (b->show_armor && p->armor == 1) {
            player_text(fx+bw*.5f+5,by+2,"ARMOR",slot_color(9),RT_LEFT,10*text_scale);
        }
        if (b->show_status && p->dead) {
            player_text(fx,by+bh*.5f,"DOWN",slot_color(5),RT_CENTER,10*text_scale);
        }
        drawn++;
    }

    /* Each active mode keeps its own capture zone and visibility switch. */
    for(int mode=0;mode<2;++mode){
        if(mode?!(b->mb_on&&b->mb_show_fov):!(b->aa_on&&b->aa_show_fov))continue;
        int r = mode ? b->mb_fov_px : b->aa_fov_px;
        if (r < 10) r = 10;
        if (r > 1200) r = 1200;
        r_fov_circle((float)vw*.5f,(float)vh*.5f,(float)r,slot_color(14));
    }
    draw_target_lines(cam,vw,vh,b);
    if (b->radar_on && n > 0) draw_radar(arr, n, cam, vw, vh, b);

    /* HUD draws last; starting D2D before the mesh pass would suppress chams. */

    b->telem_targets = drawn;
}
