/* rr_draw.h - ESP frame drawing for ROB RUN. */
#ifndef RR_DRAW_H
#define RR_DRAW_H

#include "rr_game.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Draws one frame of markers into the current gpu_begin()/gpu_present() pair.
 * vw/vh are the overlay surface size in pixels. */
void draw_esp(const RR_PLAYER* arr, int n, const RR_CAMERA* cam, int vw, int vh);
/* Publish the actual selected world point from the input worker. NULL clears it.
 * mode 0 = aimbot, 1 = silent. Rendering reads a synchronized copy. */
void rr_draw_target(int mode, const RR_V3* point);



#ifdef __cplusplus
}
#endif

#endif /* RR_DRAW_H */
