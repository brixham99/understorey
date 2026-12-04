/* raster.h - Modern Game Studio software 3D renderer.
 * Renders into a small 32-bit XRGB colour buffer with a float 1/w depth buffer.
 * Perspective projection, near-plane clipping, Gouraud-coloured triangles,
 * per-vertex distance fog, depth-tested points (particles) and lines. */
#ifndef MGS_RASTER_H
#define MGS_RASTER_H
#include <stdint.h>
#include "mgs_math.h"

typedef struct {
    int w, h;
    uint32_t *color;      /* 0x00RRGGBB, row-major, w*h */
    float *depth;         /* 1/w, 0 = infinitely far */
    mat4 vp;              /* view-projection */
    vec3 eye;
    float focal;          /* pixels per world unit at distance 1 */
    float fog_start, fog_end;
    vec3 fog;             /* fog colour, 0..255 */
    int stat_tris;        /* triangles rasterised this frame */
} mgs_rt;

int  mgs_rt_init(mgs_rt *rt, int w, int h);
void mgs_rt_free(mgs_rt *rt);
void mgs_rt_clear_depth(mgs_rt *rt);
/* proj_m5 = proj.m[5] (1/tan(fovy/2)) */
void mgs_rt_camera(mgs_rt *rt, const mat4 *view, const mat4 *proj, vec3 eye);
void mgs_rt_fog(mgs_rt *rt, vec3 rgb, float start, float end);

/* World-space triangle with per-vertex colours (0..255). cull: skip back faces
 * (front = counter-clockwise as seen by the viewer). */
void mgs_tri(mgs_rt *rt, vec3 p0, vec3 p1, vec3 p2, vec3 c0, vec3 c1, vec3 c2, int cull);
static inline void mgs_tri_flat(mgs_rt *rt, vec3 p0, vec3 p1, vec3 p2, vec3 c, int cull) { mgs_tri(rt, p0, p1, p2, c, c, c, cull); }

/* Depth-tested sprite. size in world units. additive: soft glow; else alpha blend. */
void mgs_point(mgs_rt *rt, vec3 p, vec3 rgb, float size, float alpha, int additive, int fogged);
void mgs_line(mgs_rt *rt, vec3 a, vec3 b, vec3 rgb, float alpha);
void mgs_rect(mgs_rt *rt, int x, int y, int w, int h, uint32_t rgb);
int  mgs_rt_save_ppm(const mgs_rt *rt, const char *path);

static inline uint32_t mgs_rgb(float r, float g, float b) {
    int R = (int)clampf(r, 0, 255), G = (int)clampf(g, 0, 255), B = (int)clampf(b, 0, 255);
    return (uint32_t)(R << 16 | G << 8 | B);
}
#endif
