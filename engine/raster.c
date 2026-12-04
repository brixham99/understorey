/* raster.c - the software rasteriser. Everything here runs on the CPU. */
#include "raster.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NEAR_W 0.1f

typedef struct { float x, y, z, w, r, g, b; } cvert;   /* clip space */
typedef struct { float x, y, iz, r, g, b; } svert;      /* screen space */

int mgs_rt_init(mgs_rt *rt, int w, int h) {
    memset(rt, 0, sizeof *rt);
    rt->w = w; rt->h = h;
    rt->color = calloc((size_t)w * h, 4);
    rt->depth = calloc((size_t)w * h, 4);
    rt->fog_start = 1e30f; rt->fog_end = 2e30f;
    return rt->color && rt->depth ? 0 : -1;
}

void mgs_rt_free(mgs_rt *rt) { free(rt->color); free(rt->depth); rt->color = 0; rt->depth = 0; }
void mgs_rt_clear_depth(mgs_rt *rt) { memset(rt->depth, 0, (size_t)rt->w * rt->h * 4); rt->stat_tris = 0; }

void mgs_rt_camera(mgs_rt *rt, const mat4 *view, const mat4 *proj, vec3 eye) {
    rt->vp = m4_mul(*proj, *view);
    rt->eye = eye;
    rt->focal = proj->m[5] * rt->h * 0.5f;
}

void mgs_rt_fog(mgs_rt *rt, vec3 rgb, float start, float end) {
    rt->fog = rgb; rt->fog_start = start; rt->fog_end = end > start ? end : start + 1;
}

static inline float fog_amount(const mgs_rt *rt, float w) {
    return clampf((w - rt->fog_start) / (rt->fog_end - rt->fog_start), 0.0f, 1.0f);
}

static void raster(mgs_rt *rt, svert a, svert b, svert c, int cull) {
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area > -1e-6f && area < 1e-6f) return;
    if (area > 0) { if (cull) return; svert t = b; b = c; c = t; area = -area; }

    float minx = fminf(a.x, fminf(b.x, c.x)), maxx = fmaxf(a.x, fmaxf(b.x, c.x));
    float miny = fminf(a.y, fminf(b.y, c.y)), maxy = fmaxf(a.y, fmaxf(b.y, c.y));
    int x0 = (int)floorf(minx), x1 = (int)ceilf(maxx), y0 = (int)floorf(miny), y1 = (int)ceilf(maxy);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > rt->w - 1) x1 = rt->w - 1;
    if (y1 > rt->h - 1) y1 = rt->h - 1;
    if (x0 > x1 || y0 > y1) return;
    rt->stat_tris++;

    float inv = 1.0f / area;
    /* edge functions: e0 opposite a, e1 opposite b, e2 opposite c; all <= 0 inside */
    float A0 = -(c.y - b.y), B0 = c.x - b.x;
    float A1 = -(a.y - c.y), B1 = a.x - c.x;
    float A2 = -(b.y - a.y), B2 = b.x - a.x;
    float px = x0 + 0.5f, py = y0 + 0.5f;
    float e0r = B0 * (py - b.y) + A0 * (px - b.x);
    float e1r = B1 * (py - c.y) + A1 * (px - c.x);
    float e2r = B2 * (py - a.y) + A2 * (px - a.x);

#define GRAD(f) float d##f##x = (A0 * a.f + A1 * b.f + A2 * c.f) * inv, \
                      d##f##y = (B0 * a.f + B1 * b.f + B2 * c.f) * inv, \
                      f##r = (e0r * a.f + e1r * b.f + e2r * c.f) * inv
    GRAD(iz); GRAD(r); GRAD(g); GRAD(b);
#undef GRAD

    for (int y = y0; y <= y1; y++) {
        float e0 = e0r, e1 = e1r, e2 = e2r, iz = izr, r = rr, g = gr, bb = br;
        uint32_t *cp = rt->color + (size_t)y * rt->w;
        float *zp = rt->depth + (size_t)y * rt->w;
        int seen = 0;
        for (int x = x0; x <= x1; x++) {
            if (e0 <= 0 && e1 <= 0 && e2 <= 0) {
                seen = 1;
                if (iz > zp[x]) {
                    zp[x] = iz;
                    cp[x] = (uint32_t)((int)r << 16 | (int)g << 8 | (int)bb);
                }
            } else if (seen) break;
            e0 += A0; e1 += A1; e2 += A2; iz += dizx; r += drx; g += dgx; bb += dbx;
        }
        e0r += B0; e1r += B1; e2r += B2; izr += dizy; rr += dry; gr += dgy; br += dby;
    }
}

static inline cvert clip_lerp(cvert a, cvert b, float t) {
    cvert r = { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t,
                a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
    return r;
}

static inline svert to_screen(const mgs_rt *rt, cvert v) {
    float iw = 1.0f / v.w;
    svert s = { (v.x * iw * 0.5f + 0.5f) * rt->w, (0.5f - v.y * iw * 0.5f) * rt->h, iw, v.r, v.g, v.b };
    return s;
}

void mgs_tri(mgs_rt *rt, vec3 p0, vec3 p1, vec3 p2, vec3 c0, vec3 c1, vec3 c2, int cull) {
    vec3 P[3] = { p0, p1, p2 }, C[3] = { c0, c1, c2 };
    cvert v[3];
    for (int i = 0; i < 3; i++) {
        vec4 q = m4_xform(&rt->vp, P[i]);
        float f = fog_amount(rt, q.w);
        vec3 c = v3_lerp(C[i], rt->fog, f);
        cvert cv = { q.x, q.y, q.z, q.w, clampf(c.x, 0, 254.5f), clampf(c.y, 0, 254.5f), clampf(c.z, 0, 254.5f) };
        v[i] = cv;
    }
    /* trivial reject against side planes */
    if (v[0].x > v[0].w && v[1].x > v[1].w && v[2].x > v[2].w) return;
    if (v[0].x < -v[0].w && v[1].x < -v[1].w && v[2].x < -v[2].w) return;
    if (v[0].y > v[0].w && v[1].y > v[1].w && v[2].y > v[2].w) return;
    if (v[0].y < -v[0].w && v[1].y < -v[1].w && v[2].y < -v[2].w) return;
    int nin = (v[0].w >= NEAR_W) + (v[1].w >= NEAR_W) + (v[2].w >= NEAR_W);
    if (nin == 0) return;
    if (nin == 3) { raster(rt, to_screen(rt, v[0]), to_screen(rt, v[1]), to_screen(rt, v[2]), cull); return; }
    /* Sutherland-Hodgman against the near plane, then fan */
    cvert out[4]; int m = 0;
    for (int i = 0; i < 3; i++) {
        cvert a = v[i], b = v[(i + 1) % 3];
        float da = a.w - NEAR_W, db = b.w - NEAR_W;
        if (da >= 0) out[m++] = a;
        if ((da >= 0) != (db >= 0)) out[m++] = clip_lerp(a, b, da / (da - db));
    }
    svert s0 = to_screen(rt, out[0]);
    for (int i = 1; i + 1 < m; i++) raster(rt, s0, to_screen(rt, out[i]), to_screen(rt, out[i + 1]), cull);
}

static inline void blend(uint32_t *dst, vec3 c, float a, int additive) {
    uint32_t d = *dst;
    float dr = (float)(d >> 16 & 255), dg = (float)(d >> 8 & 255), db = (float)(d & 255);
    if (additive) { dr += c.x * a; dg += c.y * a; db += c.z * a; }
    else { dr += (c.x - dr) * a; dg += (c.y - dg) * a; db += (c.z - db) * a; }
    *dst = mgs_rgb(dr, dg, db);
}

void mgs_point(mgs_rt *rt, vec3 p, vec3 rgb, float size, float alpha, int additive, int fogged) {
    vec4 q = m4_xform(&rt->vp, p);
    if (q.w < (additive ? NEAR_W : 1.5f)) return;   /* no giant blobs from flakes on the lens */
    float iw = 1.0f / q.w;
    float sx = (q.x * iw * 0.5f + 0.5f) * rt->w, sy = (0.5f - q.y * iw * 0.5f) * rt->h;
    float rad = size * rt->focal * iw * 0.5f;
    if (rad < 0.5f) { alpha *= rad * 2.0f; rad = 0.5f; }   /* fade sub-pixel sprites */
    if (rad > 48.0f) rad = 48.0f;
    if (fogged) {
        float f = fog_amount(rt, q.w);
        if (additive) alpha *= 1.0f - f; else rgb = v3_lerp(rgb, rt->fog, f);
    }
    if (alpha <= 0.004f) return;
    int x0 = (int)floorf(sx - rad), x1 = (int)floorf(sx + rad), y0 = (int)floorf(sy - rad), y1 = (int)floorf(sy + rad);
    if (x1 < 0 || y1 < 0 || x0 >= rt->w || y0 >= rt->h) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= rt->w) x1 = rt->w - 1;
    if (y1 >= rt->h) y1 = rt->h - 1;
    float ir2 = 1.0f / (rad * rad);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            size_t i = (size_t)y * rt->w + x;
            if (iw <= rt->depth[i]) continue;
            float a = alpha;
            if (rad > 1.5f) {
                float dx = x + 0.5f - sx, dy = y + 0.5f - sy, d2 = (dx * dx + dy * dy) * ir2;
                if (d2 >= 1.0f) continue;
                float k = 1.0f - d2; a *= additive ? k * k : k;
            }
            blend(&rt->color[i], rgb, a, additive);
        }
}

void mgs_line(mgs_rt *rt, vec3 pa, vec3 pb, vec3 rgb, float alpha) {
    vec4 a = m4_xform(&rt->vp, pa), b = m4_xform(&rt->vp, pb);
    if (a.w < NEAR_W || b.w < NEAR_W) return;
    rgb = v3_lerp(rgb, rt->fog, fog_amount(rt, a.w));
    float ia = 1.0f / a.w, ib = 1.0f / b.w;
    float ax = (a.x * ia * 0.5f + 0.5f) * rt->w, ay = (0.5f - a.y * ia * 0.5f) * rt->h;
    float bx = (b.x * ib * 0.5f + 0.5f) * rt->w, by = (0.5f - b.y * ib * 0.5f) * rt->h;
    float dx = bx - ax, dy = by - ay;
    int n = (int)fmaxf(fabsf(dx), fabsf(dy)) + 1;
    if (n > 64) n = 64;
    for (int i = 0; i < n; i++) {
        float t = n > 1 ? (float)i / (n - 1) : 0;
        int x = (int)(ax + dx * t), y = (int)(ay + dy * t);
        if (x < 0 || y < 0 || x >= rt->w || y >= rt->h) continue;
        size_t k = (size_t)y * rt->w + x;
        if (ia + (ib - ia) * t <= rt->depth[k]) continue;
        blend(&rt->color[k], rgb, alpha, 0);
    }
}

void mgs_rect(mgs_rt *rt, int x, int y, int w, int h, uint32_t rgb) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < rt->w && j < rt->h) rt->color[(size_t)j * rt->w + i] = rgb;
}

int mgs_rt_save_ppm(const mgs_rt *rt, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", rt->w, rt->h);
    for (int i = 0; i < rt->w * rt->h; i++) {
        uint32_t c = rt->color[i];
        unsigned char px[3] = { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c };
        fwrite(px, 1, 3, f);
    }
    fclose(f);
    return 0;
}
