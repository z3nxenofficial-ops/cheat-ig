/* gpu.h - Drawing interface for the ROB RUN overlay.
 *
 * Call gpu_init() once, then gpu_begin() and gpu_present() for each frame.
 * Direct2D draws screen-space shapes and text; the CPU-rasterized mesh is
 * uploaded separately and composited beneath them. Colors use straight alpha
 * at this interface and are converted as required by the backend.
 */
#ifndef WDE_GPU_H
#define WDE_GPU_H

#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 0xAARRGGBB, straight (not premultiplied) - the backend premultiplies. */
typedef uint32_t RGBA;

#define RRGB(r,g,b)      (0xFF000000u | ((uint32_t)(r)<<16) | ((uint32_t)(g)<<8) | (uint32_t)(b))
#define RARGB(a,r,g,b)   (((uint32_t)(a)<<24) | ((uint32_t)(r)<<16) | ((uint32_t)(g)<<8) | (uint32_t)(b))
#define RCOLORREF(c)     (0xFF000000u | ((uint32_t)GetRValue(c)<<16) | ((uint32_t)GetGValue(c)<<8) | (uint32_t)GetBValue(c))
#define RA(c)            ((int)(((c)>>24)&0xFF))

/* Lifecycle. */
int  gpu_init(HWND hwnd, int w, int h);   /* 1 on success, 0 = caller falls back */
void gpu_shutdown(void);
int  gpu_ready(void);
void gpu_size(int w, int h);

/* Frame. */
void gpu_begin(void);        /* clear to transparent, bind D2D target */
int  gpu_present(void);      /* 1 when accepted, 0 when caller must retry */
int  gpu_frame_ready(void);  /* nonblocking compositor pacing */
int  gpu_wait_frame(DWORD timeout_ms); /* bounded wait; call from the scheduling worker */
int  gpu_present_perf(char* output, size_t capacity);

/* State. */
void gpu_pen(RGBA c, float width);
void gpu_font(float px);     /* text size for the next r_text calls */

/* Primitives (screen space, pixels). */
void r_line(float x1, float y1, float x2, float y2);
void r_line_c(float x1, float y1, float x2, float y2, RGBA c, float w);
void r_rect(float x, float y, float w, float h, RGBA c, float stroke);
void r_fill(float x, float y, float w, float h, RGBA c);
/* Branded HUD primitives; the logo reuses the original Veil menu SVG. */
void r_panel(float x,float y,float w,float h,float radius,RGBA fill,RGBA border);
void r_brand(float x,float y,float w,float h);
/* Native weapon sprite from the shared atlas; straight tint includes fading. */
int r_weapon_icon(int icon,float x,float y,float w,float h,RGBA tint);
int r_world_icon(int cargo,int icon,float x,float y,float w,float h,float opacity);
void r_ellipse(float cx, float cy, float rx, float ry, RGBA c, float stroke);
/* Thin, alpha-blended FOV boundary with a soft halo and top-to-bottom light. */
void r_fov_circle(float cx, float cy, float radius, RGBA color);
void r_fill_ellipse(float cx, float cy, float rx, float ry, RGBA c);
int  r_fill_triangles(const float* xy, int vertex_count, const unsigned short* indices, int triangle_count, RGBA color);
int  r_fill_player_triangles(const float* xy, int vertex_count, const unsigned short* indices, int triangle_count, RGBA color);
/* Per-vertex colors retain the same single mesh batch, shading and MSAA. */
int  r_fill_player_triangles_colors(const float* xy, int vertex_count, const unsigned short* indices, int triangle_count, const RGBA* colors);
void gpu_mesh_flush(void);
/* Smoothed player silhouette with a one-pixel exterior contour. */
void gpu_player_mesh_flush(void);
void r_polyline(const float* xy, int n, RGBA c, float w);

/* Text is UTF-8. Coordinates identify the top-left of the line box unless
 * alignment changes the horizontal anchor. RT_OUTLINE adds a dark halo.
 */
#define RT_LEFT    0
#define RT_CENTER  1
#define RT_RIGHT   2
#define RT_OUTLINE 4
void r_text(float x, float y, const char* utf8, RGBA c, int flags);
void r_text_w(float x, float y, const wchar_t* s, int len, RGBA c, int flags);
float r_text_width(const char* utf8);
float r_text_height(void);

/* Character mesh layer.
 * The CPU rasterizer supplies pixels for the changed rectangle. The shader
 * expands the silhouette by outline_px pixels and draws it behind the fill.
 */
void gpu_chams_alloc(int w, int h);
void gpu_chams_upload(const uint32_t* px, int w, int h, int stride,
                      int x0, int y0, int x1, int y1);
void gpu_chams_draw(int outline_px, RGBA outline_col, float opacity);

#ifdef __cplusplus
}
#endif

#endif
