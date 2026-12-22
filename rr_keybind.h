#ifndef RR_KEYBIND_H
#define RR_KEYBIND_H
#include <stdint.h>
enum {RR_BIND_ALWAYS,RR_BIND_HOLD,RR_BIND_TOGGLE};
typedef struct {uint64_t world;int initialized,enabled,mode,key,down,latched;} RR_BIND_STATE;
/* Toggle edges are consumed even while paused. Assignment, focus, scene and
   mode changes never turn a held capture key into an activation edge. */
static inline int rr_bind_active(RR_BIND_STATE* s,int enabled,int mode,int key,int down,int allowed,uint64_t world){
    int changed=!s->initialized||s->world!=world||s->enabled!=enabled||s->mode!=mode||s->key!=key;
    if(changed){s->latched=0;s->down=down;s->initialized=1;}
    s->world=world;s->enabled=enabled;s->mode=mode;s->key=key;
    if(!enabled||!allowed||!world){s->latched=0;s->down=down;return 0;}
    if(mode==RR_BIND_ALWAYS){s->down=down;return 1;}
    if(key<1||key>254){s->latched=0;s->down=down;return 0;}
    if(mode==RR_BIND_TOGGLE){if(down&&!s->down)s->latched=!s->latched;s->down=down;return s->latched;}
    s->down=down;return mode==RR_BIND_HOLD&&down;
}
#endif
