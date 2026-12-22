#ifndef RR_PREVIEW_H
#define RR_PREVIEW_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define RR_PREVIEW_PARTS 11
#define RR_PREVIEW_MATERIALS 4
typedef struct {
    char mesh[96],material[RR_PREVIEW_MATERIALS][96];
    int materials;
    float tint[4],skin[4],offset[3],scale[3],angles[3];
    int placed;
    float placement[12];
} RR_PREVIEW_PART;
typedef struct {
    uint32_t version,stamp,pid;
    int valid,entity,parts,health,armor;
    char name[96],role[20],weapon[20];
    RR_PREVIEW_PART part[RR_PREVIEW_PARTS];
} RR_LOCAL_PREVIEW;
/* Current local appearance only. No process writes or profile changes. */
int game_local_preview(RR_LOCAL_PREVIEW* out);
#ifdef __cplusplus
}
#endif
#endif
