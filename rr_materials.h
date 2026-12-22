#ifndef RR_MATERIALS_H
#define RR_MATERIALS_H
#include "rr_game.h"
#include "rr_material_types.h"
int game_material_scene(RR_MATERIAL_SCENE* out);
int game_material_targets(RR_MATERIAL_TARGET* out,int capacity,const RR_PLAYER* players,int count);
int game_material_candidate_count(void);
int game_material_resolved_count(void);
int game_material_diag_text(char* out,size_t size);
int rr_materials_perf_text(char* out,size_t size);
void rr_materials_tick(const RR_PLAYER* players,int count);
void rr_materials_shutdown(void);
#endif
