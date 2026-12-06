/* Understorey - Modern Game Studio's first GPU game.
 *
 * Same forest, same kiwi, same kai and the same afternoon as Understorey: the world
 * generation and the whole of the game logic are compiled straight in from
 * games/understorey-sw/understorey.c (its software renderer is linked away). What
 * changes is the picture: EGL + OpenGL ES 3.1 on the Pi 5's V3D, straight onto
 * DRM/KMS through GBM, still rendered small (480x270) and upscaled with chunky
 * nearest-neighbour pixels.
 *
 * Everything is still procedural: no image files, no models. Geometry is built in
 * C at start-up; leaf litter, moss, bark, fern lace, kiwi feathers, mist and light
 * are all computed in the shaders below (embedded strings).
 */
#define main understorey_sw_main
#include "../understorey-sw/understorey.c"
#undef main
#include "gl.h"
#include "input.h"
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

/* ------------------------------------------------------------------ */
/* options & small maths                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    int headless, ih;          /* internal render height (270 or 360) */
    double seconds;
    const char *shot; int shot_frame, burst;
    const char *raw;           /* write every frame as raw RGB24 to this path (for ffmpeg) */
    int raw_scale;
    int bench;                 /* headless: glFinish each frame for honest GPU timing */
    int nfern_extra;           /* extra ground ferns (GPU budget) */
    float cam_override;        /* close-up camera for the kiwi portrait */
} glopts;

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static mat4 m4_ortho(float l, float r, float b, float t, float n, float f) {
    mat4 m = {{0}};
    m.m[0] = 2 / (r - l); m.m[5] = 2 / (t - b); m.m[10] = -2 / (f - n);
    m.m[12] = -(r + l) / (r - l); m.m[13] = -(t + b) / (t - b); m.m[14] = -(f + n) / (f - n); m.m[15] = 1;
    return m;
}

static mat4 m4_inverse(mat4 a) {
    const float *m = a.m; float inv[16];
    inv[0] = m[5]*m[10]*m[15]-m[5]*m[11]*m[14]-m[9]*m[6]*m[15]+m[9]*m[7]*m[14]+m[13]*m[6]*m[11]-m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15]+m[4]*m[11]*m[14]+m[8]*m[6]*m[15]-m[8]*m[7]*m[14]-m[12]*m[6]*m[11]+m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15]-m[4]*m[11]*m[13]-m[8]*m[5]*m[15]+m[8]*m[7]*m[13]+m[12]*m[5]*m[11]-m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]+m[4]*m[10]*m[13]+m[8]*m[5]*m[14]-m[8]*m[6]*m[13]-m[12]*m[5]*m[10]+m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15]+m[1]*m[11]*m[14]+m[9]*m[2]*m[15]-m[9]*m[3]*m[14]-m[13]*m[2]*m[11]+m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15]-m[0]*m[11]*m[14]-m[8]*m[2]*m[15]+m[8]*m[3]*m[14]+m[12]*m[2]*m[11]-m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15]+m[0]*m[11]*m[13]+m[8]*m[1]*m[15]-m[8]*m[3]*m[13]-m[12]*m[1]*m[11]+m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14]-m[0]*m[10]*m[13]-m[8]*m[1]*m[14]+m[8]*m[2]*m[13]+m[12]*m[1]*m[10]-m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15]-m[1]*m[7]*m[14]-m[5]*m[2]*m[15]+m[5]*m[3]*m[14]+m[13]*m[2]*m[7]-m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15]+m[0]*m[7]*m[14]+m[4]*m[2]*m[15]-m[4]*m[3]*m[14]-m[12]*m[2]*m[7]+m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15]-m[0]*m[7]*m[13]-m[4]*m[1]*m[15]+m[4]*m[3]*m[13]+m[12]*m[1]*m[7]-m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]+m[0]*m[6]*m[13]+m[4]*m[1]*m[14]-m[4]*m[2]*m[13]-m[12]*m[1]*m[6]+m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11]+m[1]*m[7]*m[10]+m[5]*m[2]*m[11]-m[5]*m[3]*m[10]-m[9]*m[2]*m[7]+m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11]-m[0]*m[7]*m[10]-m[4]*m[2]*m[11]+m[4]*m[3]*m[10]+m[8]*m[2]*m[7]-m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]+m[0]*m[7]*m[9]+m[4]*m[1]*m[11]-m[4]*m[3]*m[9]-m[8]*m[1]*m[7]+m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10]-m[0]*m[6]*m[9]-m[4]*m[1]*m[10]+m[4]*m[2]*m[9]+m[8]*m[1]*m[6]-m[8]*m[2]*m[5];
    float det = m[0]*inv[0]+m[1]*inv[4]+m[2]*inv[8]+m[3]*inv[12];
    mat4 r; det = fabsf(det) > 1e-20f ? 1.0f / det : 0;
    for (int i = 0; i < 16; i++) r.m[i] = inv[i] * det;
    return r;
}

/* ------------------------------------------------------------------ */
/* CPU-side geometry                                                   */
/* ------------------------------------------------------------------ */

/* materials (vertex colour alpha) */
enum { M_TERRAIN, M_BARK, M_CANOPY, M_FERNTRUNK, M_NIKAU, M_PALM, M_FUR, M_SHELL, M_BEAK,
       M_LEG, M_EYE, M_MOUND, M_WHISKER, M_CROWN };

typedef struct { float p[3], n[3], uv[2]; uint8_t c[4]; } svert;     /* 36 bytes */
typedef struct { svert *v; int n, cap; } sbuf;

static void sb_reserve(sbuf *b, int add) {
    if (b->n + add <= b->cap) return;
    while (b->n + add > b->cap) b->cap = b->cap ? b->cap * 2 : 4096;
    b->v = realloc(b->v, (size_t)b->cap * sizeof(svert));
}
static inline void sb_v(sbuf *b, vec3 p, vec3 n, float u, float v, vec3 col, int mat) {
    sb_reserve(b, 1);
    svert *s = &b->v[b->n++];
    s->p[0] = p.x; s->p[1] = p.y; s->p[2] = p.z;
    s->n[0] = n.x; s->n[1] = n.y; s->n[2] = n.z;
    s->uv[0] = u; s->uv[1] = v;
    s->c[0] = (uint8_t)clampf(col.x, 0, 255); s->c[1] = (uint8_t)clampf(col.y, 0, 255);
    s->c[2] = (uint8_t)clampf(col.z, 0, 255); s->c[3] = (uint8_t)mat;
}
static void sb_tri(sbuf *b, vec3 a, vec3 bb, vec3 c, vec3 col, int mat) {   /* flat, double-sided use */
    vec3 n = v3_norm(v3_cross(v3_sub(bb, a), v3_sub(c, a)));
    if (n.y < 0) n = v3_scale(n, -1);
    sb_v(b, a, n, 0, 0, col, mat); sb_v(b, bb, n, 0, 0, col, mat); sb_v(b, c, n, 0, 0, col, mat);
}

static void frame_of(vec3 d, vec3 *u, vec3 *v) {
    vec3 up = fabsf(d.y) > 0.95f ? v3(1, 0, 0) : v3(0, 1, 0);
    *u = v3_norm(v3_cross(d, up)); *v = v3_cross(d, *u);
}

/* tapered tube a->b with smooth radial normals. uv: x = around 0..1, y = v0 + length.
 * caps closes both ends (watertight). */
static void gtube(sbuf *b, vec3 a, vec3 e, float ra, float rb, int sides, vec3 col, int mat, float v0, int caps) {
    vec3 d = v3_sub(e, a); float len = v3_len(d); d = v3_scale(d, 1.0f / (len > 1e-6f ? len : 1));
    vec3 u, v; frame_of(d, &u, &v);
    float slope = (ra - rb) / (len > 1e-6f ? len : 1);
    for (int i = 0; i < sides; i++) {
        float a0 = i * 2 * MGS_PI / sides, a1 = (i + 1) * 2 * MGS_PI / sides;
        vec3 r0 = v3_add(v3_scale(u, cosf(a0)), v3_scale(v, sinf(a0)));
        vec3 r1 = v3_add(v3_scale(u, cosf(a1)), v3_scale(v, sinf(a1)));
        vec3 n0 = v3_norm(v3_add(r0, v3_scale(d, slope))), n1 = v3_norm(v3_add(r1, v3_scale(d, slope)));
        vec3 p0 = v3_add(a, v3_scale(r0, ra)), p1 = v3_add(a, v3_scale(r1, ra));
        vec3 p2 = v3_add(e, v3_scale(r0, rb)), p3 = v3_add(e, v3_scale(r1, rb));
        float u0 = (float)i / sides, u1 = (float)(i + 1) / sides;
        sb_v(b, p0, n0, u0, v0, col, mat); sb_v(b, p2, n0, u0, v0 + len, col, mat); sb_v(b, p1, n1, u1, v0, col, mat);
        sb_v(b, p1, n1, u1, v0, col, mat); sb_v(b, p2, n0, u0, v0 + len, col, mat); sb_v(b, p3, n1, u1, v0 + len, col, mat);
        if (caps) {
            vec3 nb = v3_scale(d, -1);
            sb_v(b, a, nb, 0.5f, v0, col, mat); sb_v(b, p1, nb, u1, v0, col, mat); sb_v(b, p0, nb, u0, v0, col, mat);
            sb_v(b, e, d, 0.5f, v0 + len, col, mat); sb_v(b, p2, d, u0, v0 + len, col, mat); sb_v(b, p3, d, u1, v0 + len, col, mat);
        }
    }
}

/* closed lumpy ellipsoid (UV sphere with poles) */
static void blob(sbuf *b, vec3 c, float rx, float ry, float rz, int la, int lb, uint32_t seed, float lump, vec3 col, int mat,
                 float shade_under) {
    vec3 ring[16][24];
    if (lb > 16) lb = 16;
    if (la > 24) la = 24;
    vec3 top = v3(c.x, c.y + ry, c.z), bot = v3(c.x, c.y - ry, c.z);
    for (int j = 0; j < lb; j++) {
        float phi = -MGS_PI / 2 + (j + 1) * MGS_PI / (lb + 1);
        for (int i = 0; i < la; i++) {
            float th = i * 2 * MGS_PI / la + j * 0.37f;
            float k = 1.0f + lump * (mgs_hashf(i + j * 31, (int)(seed & 1023), seed) - 0.5f);
            ring[j][i] = v3(c.x + cosf(phi) * cosf(th) * rx * k, c.y + sinf(phi) * ry * k, c.z + cosf(phi) * sinf(th) * rz * k);
        }
    }
#define BN(p) v3_norm(v3((p).x - c.x, ((p).y - c.y) * 0.8f + ry * 0.15f, (p).z - c.z))
#define BC(p) v3_scale(col, 1.0f - shade_under * clampf(0.5f - ((p).y - c.y) / (2 * ry), 0, 1))
    for (int j = 0; j + 1 < lb; j++)
        for (int i = 0; i < la; i++) {
            int k = (i + 1) % la;
            vec3 p00 = ring[j][i], p01 = ring[j][k], p10 = ring[j + 1][i], p11 = ring[j + 1][k];
            sb_v(b, p00, BN(p00), 0, 0, BC(p00), mat); sb_v(b, p10, BN(p10), 0, 0, BC(p10), mat); sb_v(b, p01, BN(p01), 0, 0, BC(p01), mat);
            sb_v(b, p01, BN(p01), 0, 0, BC(p01), mat); sb_v(b, p10, BN(p10), 0, 0, BC(p10), mat); sb_v(b, p11, BN(p11), 0, 0, BC(p11), mat);
        }
    for (int i = 0; i < la; i++) {
        int k = (i + 1) % la;
        vec3 a = ring[lb - 1][i], e = ring[lb - 1][k];
        sb_v(b, top, BN(top), 0, 0, BC(top), mat); sb_v(b, e, BN(e), 0, 0, BC(e), mat); sb_v(b, a, BN(a), 0, 0, BC(a), mat);
        a = ring[0][i]; e = ring[0][k];
        sb_v(b, bot, BN(bot), 0, 0, BC(bot), mat); sb_v(b, a, BN(a), 0, 0, BC(a), mat); sb_v(b, e, BN(e), 0, 0, BC(e), mat);
    }
#undef BN
#undef BC
}

/* a strip "leaf" with u along / v across (-1..1) for comb-shaped alpha-tested fronds */
static void leaf_strip(sbuf *b, vec3 *pts, int np, vec3 side, float w, float droop, vec3 col, int mat) {
    for (int i = 0; i + 1 < np; i++) {
        float u0 = (float)i / (np - 1), u1 = (float)(i + 1) / (np - 1);
        vec3 a = pts[i], c = pts[i + 1];
        vec3 t = v3_norm(v3_sub(c, a));
        vec3 dl = v3_add(v3_scale(side, -w), v3(0, -droop * w, 0)), dr = v3_add(v3_scale(side, w), v3(0, -droop * w, 0));
        vec3 nl = v3_norm(v3_cross(t, v3_scale(dl, -1))), nr = v3_norm(v3_cross(dr, t));
        if (nl.y < 0) nl = v3_scale(nl, -1);
        if (nr.y < 0) nr = v3_scale(nr, -1);
        vec3 a0 = v3_add(a, dl), a2 = v3_add(a, dr), c0 = v3_add(c, dl), c2 = v3_add(c, dr);
        sb_v(b, a, nl, u0, 0, col, mat); sb_v(b, a0, nl, u0, -1, col, mat); sb_v(b, c, nl, u1, 0, col, mat);
        sb_v(b, c, nl, u1, 0, col, mat); sb_v(b, a0, nl, u0, -1, col, mat); sb_v(b, c0, nl, u1, -1, col, mat);
        sb_v(b, a, nr, u0, 0, col, mat); sb_v(b, c, nr, u1, 0, col, mat); sb_v(b, a2, nr, u0, 1, col, mat);
        sb_v(b, c, nr, u1, 0, col, mat); sb_v(b, c2, nr, u1, 1, col, mat); sb_v(b, a2, nr, u0, 1, col, mat);
    }
}

/* ---- spatial cells: everything static is sorted into 16 m cells so a frame draws
 *      a few contiguous runs instead of thousands of objects ---- */
#define NC 25
#define CS (2 * EXT / NC)
static int cell_of(float x, float z) {
    int i = (int)((x + EXT) / CS), j = (int)((z + EXT) / CS);
    i = i < 0 ? 0 : i >= NC ? NC - 1 : i; j = j < 0 ? 0 : j >= NC ? NC - 1 : j;
    return j * NC + i;
}

static sbuf STAT, STATL;                             /* trees, trunks, tree-fern stems: near / far+shadow LOD */
static int statFirst[NC * NC], statCount[NC * NC], statLFirst[NC * NC], statLCount[NC * NC];
static int g_lod;                                   /* building the low-detail mesh */
static float cellTop[NC * NC];                      /* tallest thing in each cell */

typedef struct { float a0[4], a1[4]; } finst;       /* fern instance: pos+size, rot/seed/kind/tint */
static finst *GF; static int ngf;                   /* ground ferns */
static finst *TF; static int ntf;                   /* tree-fern crowns */
static int gfFirst[NC * NC], gfCount[NC * NC], tfFirst[NC * NC], tfCount[NC * NC];

static vec3 lin(vec3 c) { return c; }               /* palette stays 0..255 sRGB; shaders square it */

static void build_tree(sbuf *b, const tree *t) {
    uint32_t s = t->seed;
    vec3 base = v3(t->x, t->y, t->z);
    vec3 top = v3(t->x + t->lean_x * t->h, t->y + t->h, t->z + t->lean_z * t->h);
    if (t->kind == TR_NIKAU) {
        /* ringed grey-green trunk, swollen green crownshaft, arching comb fronds */
        gtube(b, base, top, t->r * 1.25f, t->r, g_lod ? 4 : 8, lin(v3(150, 150, 120)), M_NIKAU, 0, 0);
        vec3 cs = v3(top.x, top.y + 1.4f, top.z);
        gtube(b, top, cs, t->r * 1.15f, t->r * 0.8f, g_lod ? 4 : 8, lin(v3(96, 130, 70)), M_CROWN, 0, 1);
        int nf = g_lod ? 6 : 11, np = g_lod ? 3 : 7;
        for (int i = 0; i < nf; i++) {
            float a = i * 2 * MGS_PI / nf + (s & 15) * 0.1f;
            float L = t->canopy_r * (1.0f + 0.35f * mgs_hashf(i, 1, s));
            float rise = 0.55f + 0.4f * mgs_hashf(i, 2, s);
            vec3 pts[7], fw = v3(cosf(a), 0, sinf(a)), sd = v3(-sinf(a), 0, cosf(a));
            for (int k = 0; k < np; k++) {
                float u = k / (np - 1.0f);
                pts[k] = v3_add(cs, v3(fw.x * L * u, L * (rise * u - 0.75f * u * u), fw.z * L * u));
            }
            leaf_strip(b, pts, np, sd, L * 0.28f, 0.5f, lin(v3(70, 120, 50)), M_PALM);
        }
        return;
    }
    vec3 bark;
    switch (t->kind) {
    case TR_ANCIENT: bark = v3(92, 76, 62); break;
    case TR_MATURE:  bark = v3(104, 90, 74); break;
    default:         bark = v3(118, 106, 86); break;
    }
    int sides = g_lod ? (t->kind == TR_ANCIENT ? 6 : 4) : t->kind == TR_ANCIENT ? 10 : t->kind == TR_MATURE ? 7 : 5;
    /* trunk: flared foot then 3 gently bending segments */
    vec3 p[5]; float r[5];
    for (int k = 0; k < 5; k++) {
        float u = k / 4.0f;
        p[k] = v3_lerp(base, top, u);
        if (k > 0 && k < 4) { p[k].x += (mgs_hashf(k, 2, s) - 0.5f) * t->r * 1.6f; p[k].z += (mgs_hashf(k, 3, s) - 0.5f) * t->r * 1.6f; }
        r[k] = t->r * (1.15f - 0.55f * u);
    }
    float foot = t->kind == TR_YOUNG ? 1.3f : 1.8f;
    vec3 f0 = v3(base.x, base.y - 0.4f, base.z), f1 = v3_lerp(base, top, 0.06f);
    gtube(b, f0, f1, t->r * foot, r[0], sides, bark, M_BARK, 0, 0);
    float vv = v3_len(v3_sub(f1, f0));
    vec3 prev = f1; float pr = r[0];
    for (int k = g_lod ? 2 : 1; k < 5; k += g_lod ? 2 : 1) {
        gtube(b, prev, p[k], pr, r[k], sides, bark, M_BARK, vv, k == 4);
        vv += v3_len(v3_sub(p[k], prev)); prev = p[k]; pr = r[k];
    }
    if (t->kind == TR_ANCIENT && !g_lod) {   /* buttress fins */
        for (int i = 0; i < 6; i++) {
            float a = i * 2 * MGS_PI / 6 + (s & 7);
            vec3 r0 = v3(t->x + cosf(a) * t->r * 0.5f, t->y + 3.5f, t->z + sinf(a) * t->r * 0.5f);
            vec3 r1 = v3(t->x + cosf(a) * t->r * 3.2f, gh(t->x + cosf(a) * t->r * 3.2f, t->z + sinf(a) * t->r * 3.2f) - 0.1f, t->z + sinf(a) * t->r * 3.2f);
            vec3 r2 = v3(t->x + cosf(a) * t->r * 0.6f, t->y - 0.2f, t->z + sinf(a) * t->r * 0.6f);
            vec3 side = v3(-sinf(a) * t->r * 0.25f, 0, cosf(a) * t->r * 0.25f);
            sb_tri(b, v3_add(r0, side), r1, v3_add(r2, side), bark, M_BARK);
            sb_tri(b, v3_sub(r0, side), v3_sub(r2, side), r1, bark, M_BARK);
        }
    }
    /* canopy: leafy masses on short boughs */
    vec3 leaf;
    float lv = mgs_hashf(5, 6, s);
    if (t->kind == TR_ANCIENT) leaf = v3_lerp(v3(52, 86, 40), v3(70, 100, 46), lv);
    else if (t->kind == TR_MATURE) leaf = v3_lerp(v3(60, 98, 44), v3(84, 120, 52), lv);
    else leaf = v3_lerp(v3(88, 132, 56), v3(116, 152, 64), lv);
    int nb = g_lod ? (t->kind == TR_ANCIENT ? 3 : t->kind == TR_MATURE ? 2 : 1) : t->kind == TR_ANCIENT ? 5 : t->kind == TR_MATURE ? 3 : 2;
    for (int k = 0; k < nb; k++) {
        float a = k * 2 * MGS_PI / nb + (s & 31) * 0.2f;
        float rr = k == 0 ? 0 : t->canopy_r * (0.45f + 0.2f * mgs_hashf(k, 7, s));
        vec3 c = v3(top.x + cosf(a) * rr, top.y + t->canopy_h * (k == 0 ? 0.3f : -0.15f) + (mgs_hashf(k, 9, s) - 0.5f) * 2.5f,
                    top.z + sinf(a) * rr);
        float rx = t->canopy_r * (k == 0 ? 0.75f : 0.55f) * (0.85f + 0.3f * mgs_hashf(k, 11, s));
        if (k > 0 && !g_lod) {
            vec3 from = v3_lerp(p[3], top, 0.5f);
            gtube(b, from, v3_lerp(from, c, 0.85f), t->r * 0.35f, t->r * 0.12f, 5, bark, M_BARK, 0, 1);
        }
        blob(b, c, rx, t->canopy_h * (k == 0 ? 1.0f : 0.8f), rx * (0.9f + 0.2f * mgs_hashf(k, 13, s)),
             g_lod ? 6 : t->kind == TR_YOUNG ? 7 : 10, g_lod ? 3 : t->kind == TR_YOUNG ? 4 : 6, s + k * 17, 0.45f, leaf, M_CANOPY, 0.55f);
    }
}

static void build_treefern_stem(sbuf *b, const fern *f) {
    float th = f->size * 0.8f;
    vec3 base = v3(f->x, f->y - 0.2f, f->z), top = v3(f->x, f->y + th, f->z);
    gtube(b, base, top, 0.13f + 0.05f * f->size, 0.10f + 0.035f * f->size, g_lod ? 4 : 6, lin(v3(66, 48, 34)), M_FERNTRUNK, 0, 1);
    if (g_lod) return;
    /* the dead brown skirt hanging below the crown (ponga / wheki) */
    for (int i = 0; i < 5; i++) {
        float a = f->rot + i * 2 * MGS_PI / 5 + 0.3f;
        vec3 pts[3];
        for (int k = 0; k < 3; k++) {
            float u = k / 2.0f;
            pts[k] = v3(top.x + cosf(a) * (0.12f + 0.35f * u), top.y - 0.05f - f->size * 0.55f * u * (0.6f + 0.4f * u), top.z + sinf(a) * (0.12f + 0.35f * u));
        }
        leaf_strip(b, pts, 3, v3(-sinf(a), 0, cosf(a)), 0.18f, 0.2f, lin(v3(110, 78, 46)), M_PALM);
    }
}

static int cmp_cell;   /* unused helper for qsort context */
typedef struct { int cell, idx; } cellref;
static int by_cell(const void *a, const void *b) {
    const cellref *x = a, *y = b;
    return x->cell != y->cell ? x->cell - y->cell : x->idx - y->idx;
}

/* extra ground ferns for the GPU: a denser understorey (own RNG so the game's
 * random stream - and so the kiwi's afternoon - is identical to the software build) */
static fern *XF; static int nxf;
static void place_extra_ferns(uint32_t seed, int want) {
    free(XF); XF = malloc(sizeof(fern) * (size_t)(want > 0 ? want : 1)); nxf = 0;
    if (want <= 0) return;
    uint32_t r = seed ^ 0xBEEFu;
    int G_ = (int)sqrtf(want * 1.6f);
    float span = 2 * EXT - 6;
    /* trunk lookup grid */
    static int tgrid[NC * NC][48]; static int tgn[NC * NC];
    memset(tgn, 0, sizeof tgn);
    for (int t = 0; t < ntree; t++) { int c = cell_of(TREES[t].x, TREES[t].z); if (tgn[c] < 48) tgrid[c][tgn[c]++] = t; }
    for (int j = 0; j < G_ && nxf < want; j++)
        for (int i = 0; i < G_ && nxf < want; i++) {
            float x = -EXT + 3 + (i + mgs_randf(&r)) * span / G_;
            float z = -EXT + 3 + (j + mgs_randf(&r)) * span / G_;
            float dens = mgs_fbm2(x * 0.02f + 3, z * 0.02f, 3, 64, seed + 5);
            if (mgs_randf(&r) > dens * 1.5f - 0.15f) continue;
            int c = cell_of(x, z), blocked = 0;
            for (int k = 0; k < tgn[c] && !blocked; k++) {
                const tree *tr = &TREES[tgrid[c][k]];
                float dx = tr->x - x, dz = tr->z - z;
                if (dx * dx + dz * dz < (tr->r * 1.8f + 0.5f) * (tr->r * 1.8f + 0.5f)) blocked = 1;
            }
            if (blocked) continue;
            fern f; f.x = x; f.z = z; f.y = gh(x, z); f.kind = FN_GROUND;
            f.size = mgs_randr(&r, 0.6f, 1.6f); f.rot = mgs_randf(&r) * 2 * MGS_PI; f.seed = mgs_rand(&r);
            XF[nxf++] = f;
        }
}

static void fern_inst(finst *o, const fern *f) {
    o->a0[0] = f->x; o->a0[1] = f->y; o->a0[2] = f->z; o->a0[3] = f->size;
    o->a1[0] = f->rot; o->a1[1] = (f->seed & 0xFFFF) / 65536.0f; o->a1[2] = f->kind == FN_TREE;
    o->a1[3] = mgs_hashf((int)(f->seed & 255), 9, f->seed);
}

/* terrain mesh */
typedef struct { float p[3], n[3], m[2]; } tvert;
static tvert *TV; static uint32_t *TI, *TIL;   /* full and half-res (far / shadow) chunk indices */
#define TCH 20                                     /* 16x16-cell chunks */
static float chunkMin[TCH * TCH], chunkMax[TCH * TCH];
static float HOL[NG * NG];                         /* hollowness: where mist pools */
static float AO[NG * NG];

static void build_terrain_mesh(void) {
    /* ambient occlusion from trunks and ferns, splatted onto the grid */
    for (int k = 0; k < NG * NG; k++) AO[k] = 1.0f;
    for (int t = 0; t < ntree; t++) {
        const tree *tr = &TREES[t];
        float R = tr->r * 5 + 1.5f;
        int i0 = (int)((tr->x - R + EXT) / CELL), i1 = (int)((tr->x + R + EXT) / CELL) + 1;
        int j0 = (int)((tr->z - R + EXT) / CELL), j1 = (int)((tr->z + R + EXT) / CELL) + 1;
        for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) {
            if (i < 0 || j < 0 || i > N || j > N) continue;
            float dx = -EXT + i * CELL - tr->x, dz = -EXT + j * CELL - tr->z;
            float d = sqrtf(dx * dx + dz * dz) - tr->r;
            AO[j * NG + i] *= 1.0f - 0.55f * expf(-fmaxf(d, 0) / (tr->r * 1.5f + 0.4f));
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        const fern *arr = pass ? XF : FERNS; int n = pass ? nxf : nfern;
        for (int k = 0; k < n; k++) {
            int i = (int)roundf((arr[k].x + EXT) / CELL), j = (int)roundf((arr[k].z + EXT) / CELL);
            if (i < 0 || j < 0 || i > N || j > N) continue;
            AO[j * NG + i] *= arr[k].kind == FN_TREE ? 0.75f : 0.86f;
        }
    }
    /* hollowness = (heavily blurred height) - height */
    static float tmp[NG * NG], blur[NG * NG];
    const int R = 10;
    for (int j = 0; j <= N; j++) for (int i = 0; i <= N; i++) {
        float s = 0; int c = 0;
        for (int k = -R; k <= R; k++) { int ii = i + k; if (ii < 0 || ii > N) continue; s += HGT[j * NG + ii]; c++; }
        tmp[j * NG + i] = s / c;
    }
    for (int j = 0; j <= N; j++) for (int i = 0; i <= N; i++) {
        float s = 0; int c = 0;
        for (int k = -R; k <= R; k++) { int jj = j + k; if (jj < 0 || jj > N) continue; s += tmp[jj * NG + i]; c++; }
        blur[j * NG + i] = s / c;
    }
    for (int k = 0; k < NG * NG; k++) HOL[k] = blur[k] - HGT[k];

    if (!TV) TV = malloc(sizeof(tvert) * NG * NG);
    for (int j = 0; j <= N; j++) for (int i = 0; i <= N; i++) {
        tvert *v = &TV[j * NG + i];
        v->p[0] = -EXT + i * CELL; v->p[1] = HGT[j * NG + i]; v->p[2] = -EXT + j * CELL;
        vec3 n = vnorm_grid(i, j);
        v->n[0] = n.x; v->n[1] = n.y; v->n[2] = n.z;
        v->m[0] = MOSS[j * NG + i]; v->m[1] = AO[j * NG + i];
    }
    if (!TI) TI = malloc(sizeof(uint32_t) * N * N * 6);
    int q = 0;
    for (int cj = 0; cj < TCH; cj++) for (int ci = 0; ci < TCH; ci++) {
        float mn = 1e9f, mx = -1e9f;
        for (int j = cj * 16; j < cj * 16 + 16; j++) for (int i = ci * 16; i < ci * 16 + 16; i++) {
            uint32_t a = j * NG + i, b = a + 1, c = a + NG, d = c + 1;
            TI[q++] = a; TI[q++] = c; TI[q++] = b; TI[q++] = b; TI[q++] = c; TI[q++] = d;
            mn = fminf(mn, HGT[a]); mx = fmaxf(mx, HGT[a]);
        }
        chunkMin[cj * TCH + ci] = mn; chunkMax[cj * TCH + ci] = mx;
    }
    if (!TIL) TIL = malloc(sizeof(uint32_t) * N * N * 6 / 4);
    q = 0;
    for (int cj = 0; cj < TCH; cj++) for (int ci = 0; ci < TCH; ci++)
        for (int j = cj * 16; j < cj * 16 + 16; j += 2) for (int i = ci * 16; i < ci * 16 + 16; i += 2) {
            uint32_t a = j * NG + i, b = a + 2, c = a + 2 * NG, d = c + 2;
            TIL[q++] = a; TIL[q++] = c; TIL[q++] = b; TIL[q++] = b; TIL[q++] = c; TIL[q++] = d;
        }
}

static void build_static(void) {
    /* trees + tree-fern stems, sorted by cell */
    int nobj = ntree + nfern;
    cellref *refs = malloc(sizeof(cellref) * (size_t)nobj); int nr = 0;
    for (int t = 0; t < ntree; t++) refs[nr++] = (cellref){ cell_of(TREES[t].x, TREES[t].z), t };
    for (int f = 0; f < nfern; f++) if (FERNS[f].kind == FN_TREE) refs[nr++] = (cellref){ cell_of(FERNS[f].x, FERNS[f].z), ntree + f };
    qsort(refs, nr, sizeof *refs, by_cell);
    STAT.n = 0; STATL.n = 0;
    memset(statCount, 0, sizeof statCount);
    for (int c = 0; c < NC * NC; c++) cellTop[c] = gh((c % NC + 0.5f) * CS - EXT, (c / NC + 0.5f) * CS - EXT) + 6;
    int k = 0;
    for (int c = 0; c < NC * NC; c++) {
        statFirst[c] = STAT.n; statLFirst[c] = STATL.n;
        while (k < nr && refs[k].cell == c) {
            int id = refs[k++].idx;
            if (id < ntree) {
                g_lod = 0; build_tree(&STAT, &TREES[id]); g_lod = 1; build_tree(&STATL, &TREES[id]);
                cellTop[c] = fmaxf(cellTop[c], TREES[id].y + TREES[id].h + TREES[id].canopy_h * 2);
            } else { g_lod = 0; build_treefern_stem(&STAT, &FERNS[id - ntree]); g_lod = 1; build_treefern_stem(&STATL, &FERNS[id - ntree]); }
        }
        g_lod = 0;
        statCount[c] = STAT.n - statFirst[c]; statLCount[c] = STATL.n - statLFirst[c];
    }
    /* fern instances, sorted by cell */
    free(GF); free(TF);
    GF = malloc(sizeof(finst) * (size_t)(nfern + nxf)); TF = malloc(sizeof(finst) * (size_t)nfern);
    ngf = ntf = 0;
    cellref *fr = malloc(sizeof(cellref) * (size_t)(nfern + nxf)); int nf = 0;
    for (int f = 0; f < nfern; f++) fr[nf++] = (cellref){ cell_of(FERNS[f].x, FERNS[f].z), f };
    for (int f = 0; f < nxf; f++) fr[nf++] = (cellref){ cell_of(XF[f].x, XF[f].z), nfern + f };
    qsort(fr, nf, sizeof *fr, by_cell);
    k = 0;
    for (int c = 0; c < NC * NC; c++) {
        gfFirst[c] = ngf; tfFirst[c] = ntf;
        while (k < nf && fr[k].cell == c) {
            int id = fr[k++].idx;
            const fern *f = id < nfern ? &FERNS[id] : &XF[id - nfern];
            if (f->kind == FN_TREE) fern_inst(&TF[ntf++], f); else fern_inst(&GF[ngf++], f);
        }
        gfCount[c] = ngf - gfFirst[c]; tfCount[c] = ntf - tfFirst[c];
    }
    free(refs); free(fr);
    (void)cmp_cell;
}

/* game world: identical call order to understorey.c's build_world (same RNG stream),
 * minus its CPU light bake (the GPU lights the forest per pixel instead) */
static int g_extra = 12000;
static void gl_build_world(void) {
    double t0 = now_s();
    gen_terrain(G.seed);
    place_trees(G.seed);
    place_ferns(G.seed);
    G.pos = free_spot(0, 0, 0, 30);
    G.last_px = G.pos.x; G.last_pz = G.pos.z; G.stuck_t = 0; G.sidestep = 0;
    if (G.side_dir == 0) G.side_dir = 1;
    G.yaw = G.cam_yaw = mgs_randf(&G.rng) * 2 * MGS_PI;
    G.speed = 0; G.step = 0; G.probe = 0; G.sniff = 0;
    G.dusk = 0; G.state = 0; G.done_t = 0; G.t = 0;
    place_food();
    init_particles();
    G.cam = v3(G.pos.x - sinf(G.yaw) * 3.6f, G.pos.y + 1.6f, G.pos.z - cosf(G.yaw) * 3.6f);
    G.look = v3(G.pos.x + sinf(G.yaw) * 4.0f, G.pos.y + 0.6f, G.pos.z + cosf(G.yaw) * 4.0f);
    place_extra_ferns(G.seed, g_extra);
    build_terrain_mesh();
    build_static();
    printf("understorey: %d trees, %d ferns (+%d GPU extras: %d ground, %d tree ferns), world built in %.2fs, %d+%d static verts\n",
           ntree, nfern, nxf, ngf, ntf, now_s() - t0, STAT.n, STATL.n);
}

/* ------------------------------------------------------------------ */
/* the kiwi: one watertight lofted body (rump -> neck -> head), fur     */
/* shells, long down-curved beak, eyes, whiskers, scaled legs, 3 toes   */
/* ------------------------------------------------------------------ */

static float smaxf(float a, float b, float k) {
    float h = clampf(0.5f + 0.5f * (a - b) / k, 0, 1);
    return lerpf(b, a, h) + k * h * (1 - h);
}
static float kiwi_r(float t) {
    float x = 2 * (t / 0.74f) - 1;
    float rb = x < 1 ? 0.265f * sqrtf(fmaxf(0, 1 - x * x)) * (1 - 0.17f * x) : 0;      /* egg: plump rump */
    float rn = 0.072f * smoothstepf(0.55f, 0.66f, t) * (1 - smoothstepf(0.90f, 0.99f, t)); /* short neck */
    float xh = (t - 0.875f) / 0.125f;
    float rh = 0.094f * sqrtf(fmaxf(0, 1 - xh * xh));                                    /* small head */
    return smaxf(rb, smaxf(rn, rh, 0.035f), 0.055f);
}
static float kiwi_z(float t) { return lerpf(-0.42f, 0.40f, t); }
static float kiwi_y(float t) { return 0.335f + 0.055f * smoothstepf(0.15f, 0.7f, t) + 0.035f * smoothstepf(0.68f, 0.95f, t); }

static struct { float roll, pitch, head, bob, c, s; vec3 p; float size; } KK;
#define K_PIVOT_Z 0.09f
#define K_PIVOT_Y 0.39f
static vec3 k_head(vec3 l, float w) {             /* rotate head/neck about the neck base */
    float a = KK.head * w; if (a == 0) return l;
    float y = l.y - K_PIVOT_Y, z = l.z - K_PIVOT_Z;
    float ca = cosf(a), sa = sinf(a);
    return v3(l.x, K_PIVOT_Y + y * ca - z * sa, K_PIVOT_Z + y * sa + z * ca);
}
static vec3 k_dir_head(vec3 d, float w) {
    float a = KK.head * w; float ca = cosf(a), sa = sinf(a);
    return v3(d.x, d.y * ca - d.z * sa, d.y * sa + d.z * ca);
}
static vec3 k_xf(vec3 l, int normal) {            /* local -> world: waddle roll, body pitch, yaw */
    float cr = cosf(KK.roll), sr = sinf(KK.roll);
    float x = l.x * cr - l.y * sr, y = l.x * sr + l.y * cr, z = l.z;
    float cp = cosf(KK.pitch), sp = sinf(KK.pitch);
    float y2 = y * cp - z * sp, z2 = y * sp + z * cp;
    vec3 r = v3(x * KK.c + z2 * KK.s, y2, -x * KK.s + z2 * KK.c);
    if (normal) return r;
    return v3_add(KK.p, v3_scale(v3(r.x, r.y + KK.bob, r.z), KK.size));
}

static sbuf KB, KL;   /* kiwi tris (local space, transformed at the end), whisker lines */

static void build_kiwi(sbuf *out, sbuf *lines, vec3 pos, float yaw, float step, float speed, float probe) {
    float sf = clampf(speed / 2.0f, 0, 1), pr = fmaxf(0, probe);
    KK.p = pos; KK.size = 1.0f; KK.c = cosf(yaw); KK.s = sinf(yaw);
    KK.roll = sinf(step) * 0.075f * sf;                       /* waddle */
    KK.bob = fabsf(sinf(step)) * 0.022f * sf + 0.006f * sinf(G.t * 2.1f) * (1 - sf);   /* breathing when still */
    KK.pitch = 0.08f + pr * 0.22f;
    KK.head = 0.10f + pr * 0.85f + 0.05f * sinf(G.t * 3.7f) * G.sniff;   /* sniffing twitch near kai */
    KB.n = 0; lines->n = 0;
    sbuf *b = &KB;

    enum { NR = 28, NA = 22 };
    static vec3 P[NR][NA], Nn[NR][NA]; static float T[NR];
    vec3 tailp = v3(0, kiwi_y(0), kiwi_z(0) - 0.004f), headp;
    for (int j = 0; j < NR; j++) {
        float t = (j + 1.0f) / (NR + 1.0f);
        T[j] = t;
        float R = kiwi_r(t), zc = kiwi_z(t), yc = kiwi_y(t), w = smoothstepf(0.60f, 0.86f, t);
        for (int i = 0; i < NA; i++) {
            float a = i * 2 * MGS_PI / NA;
            float shag = t < 0.78f ? 1.0f + 0.07f * (mgs_hashf(i, j, 913) - 0.5f) : 1.0f;
            float ry = cosf(a) > 0 ? 1.04f : 0.90f;            /* flatter belly */
            vec3 l = v3(sinf(a) * R * shag, yc + cosf(a) * R * ry * shag, zc);
            P[j][i] = k_head(l, w);
        }
    }
    headp = k_head(v3(0, kiwi_y(1), kiwi_z(1) + 0.004f), 1);
    for (int j = 0; j < NR; j++)
        for (int i = 0; i < NA; i++) {
            vec3 du = v3_sub(P[j][(i + 1) % NA], P[j][(i + NA - 1) % NA]);
            vec3 a = j > 0 ? P[j - 1][i] : tailp, c = j < NR - 1 ? P[j + 1][i] : headp;
            vec3 n = v3_norm(v3_cross(v3_sub(c, a), du));
            vec3 ctr = v3_scale(v3_add(P[j][0], P[j][NA / 2]), 0.5f);
            if (v3_dot(n, v3_sub(P[j][i], ctr)) < 0) n = v3_scale(n, -1);
            Nn[j][i] = n;
        }
    /* body + two fur shells (shells: alpha-tested hair strands -> shaggy silhouette) */
    for (int sh = 0; sh < 3; sh++) {
        float off = sh * 0.011f;
        int mat = sh ? M_SHELL : M_FUR;
        vec3 col = v3(130, 98, 64 + sh * 90);
#define KV(j, i) sb_v(b, v3_add(P[j][(i) % NA], v3_scale(Nn[j][(i) % NA], off)), Nn[j][(i) % NA], T[j], (float)(i) / NA, col, mat)
        for (int j = 0; j + 1 < NR; j++)
            for (int i = 0; i < NA; i++) {
                int k = i + 1;
                KV(j, i); KV(j + 1, i); KV(j, k);
                KV(j, k); KV(j + 1, i); KV(j + 1, k);
            }
        if (sh == 0)                     /* poles close the mesh: rump and the face behind the beak */
            for (int i = 0; i < NA; i++) {
                int k = (i + 1) % NA;
                sb_v(b, tailp, v3(0, 0, -1), 0, 0, col, mat); KV(0, k); KV(0, i);
                vec3 hn = k_dir_head(v3(0, 0, 1), 1);
                sb_v(b, headp, hn, 1, 0, col, mat); KV(NR - 1, i); KV(NR - 1, k);
            }
#undef KV
    }
    /* beak: long, slender, slightly down-curved, ivory; nostrils at the tip (shader) */
    {
        float tb = 0.975f;
        vec3 B = k_head(v3(0, kiwi_y(tb) - 0.012f, kiwi_z(tb) - 0.01f), 1);
        vec3 F = k_dir_head(v3(0, -0.22f, 0.975f), 1), D = k_dir_head(v3(0, -0.975f, -0.22f), 1);
        float L = 0.60f;
        vec3 prev = B; float pr0 = 0.027f;
        for (int k = 1; k <= 10; k++) {
            float s = k / 10.0f;
            vec3 q = v3_add(B, v3_add(v3_scale(F, L * s), v3_scale(D, 0.075f * s * s)));
            float r = 0.027f * (1 - s) + 0.0045f;
            gtube(b, prev, q, pr0, r, 7, v3(226, 210, 172), M_BEAK, (k - 1) / 10.0f * L, k == 1 || k == 10);
            prev = q; pr0 = r;
        }
        /* rictal bristles: fine dark whiskers fanning from the beak base */
        for (int sd = -1; sd <= 1; sd += 2)
            for (int w = 0; w < 3; w++) {
                vec3 o = v3_add(B, v3(sd * 0.03f, 0.008f - w * 0.012f, 0.0f));
                vec3 e = v3_add(o, k_dir_head(v3(sd * (0.075f + 0.02f * w), 0.02f - w * 0.025f, 0.09f - 0.01f * w), 1));
                sb_v(lines, o, v3(0, 1, 0), 0, 0, v3(40, 30, 22), M_WHISKER);
                sb_v(lines, e, v3(0, 1, 0), 1, 0, v3(40, 30, 22), M_WHISKER);
            }
    }
    /* eyes: small, dark, glossy, well forward near the beak base */
    for (int sd = -1; sd <= 1; sd += 2) {
        float te = 0.935f, R = kiwi_r(te), a = sd * 1.18f;
        vec3 e = k_head(v3(sinf(a) * R * 0.93f, kiwi_y(te) + cosf(a) * R * 0.93f, kiwi_z(te)), 1);
        blob(b, e, 0.0155f, 0.0155f, 0.0155f, 8, 5, 7, 0, v3(14, 10, 8), M_EYE, 0);
    }
    /* legs: feathered thighs, short scaled tarsi, pale feet with three forward toes + hind toe */
    for (int sd = -1; sd <= 1; sd += 2) {
        float ph = step + (sd > 0 ? 0 : MGS_PI);
        float sw = sinf(ph) * 0.11f * sf, lift = fmaxf(0, cosf(ph)) * 0.055f * sf;
        float fy = -KK.bob;                         /* feet stay planted */
        vec3 hip = v3(sd * 0.09f, 0.24f, 0.0f);
        vec3 knee = v3(sd * 0.105f, 0.15f + lift * 0.4f, 0.05f + sw * 0.5f);
        vec3 ankle = v3(sd * 0.11f, fy + 0.035f + lift, 0.015f + sw);
        gtube(b, hip, knee, 0.062f, 0.042f, 8, v3(120, 90, 58), M_FUR, 0, 1);
        blob(b, knee, 0.036f, 0.036f, 0.036f, 8, 5, 3, 0, v3(176, 160, 130), M_LEG, 0);
        gtube(b, knee, ankle, 0.027f, 0.022f, 7, v3(176, 160, 130), M_LEG, 0, 1);
        blob(b, ankle, 0.025f, 0.022f, 0.025f, 7, 4, 5, 0, v3(176, 160, 130), M_LEG, 0);
        for (int t = -1; t <= 2; t++) {
            float ang = t == 2 ? MGS_PI : t * 0.42f;
            float len = t == 2 ? 0.035f : (t == 0 ? 0.12f : 0.10f);
            vec3 tip = v3_add(ankle, v3(sinf(ang) * len + sd * 0.005f, -0.025f - lift * 0.3f, cosf(ang) * len));
            if (tip.y < fy + 0.004f) tip.y = fy + 0.004f;
            gtube(b, ankle, tip, 0.013f, 0.0045f, 5, v3(186, 170, 140), M_LEG, 0, 1);
        }
    }
    /* transform everything to world space */
    sb_reserve(out, KB.n);
    for (int i = 0; i < KB.n; i++) {
        svert v = KB.v[i];
        vec3 p = k_xf(v3(v.p[0], v.p[1], v.p[2]), 0), n = k_xf(v3(v.n[0], v.n[1], v.n[2]), 1);
        v.p[0] = p.x; v.p[1] = p.y; v.p[2] = p.z; v.n[0] = n.x; v.n[1] = n.y; v.n[2] = n.z;
        out->v[out->n++] = v;
    }
    for (int i = 0; i < lines->n; i++) {
        vec3 p = k_xf(v3(lines->v[i].p[0], lines->v[i].p[1], lines->v[i].p[2]), 0);
        lines->v[i].p[0] = p.x; lines->v[i].p[1] = p.y; lines->v[i].p[2] = p.z;
    }
}

/* kai patches: little mounds of disturbed litter */
static void build_mounds(sbuf *b) {
    for (int k = 0; k < NFOOD; k++) {
        const food *f = &G.fd[k];
        if (f->found) continue;
        float dx = f->p.x - G.cam.x, dz = f->p.z - G.cam.z;
        if (dx * dx + dz * dz > 60 * 60) continue;
        blob(b, v3(f->p.x, f->p.y - 0.02f, f->p.z), 0.46f, 0.15f, 0.42f, 12, 5, 31 + k, 0.35f, v3(96, 66, 40), M_MOUND, 0.3f);
    }
}

/* particles: xyz+size, rgb+alpha (alpha < 0 -> mote that glows only where the sun reaches) */
typedef struct { float p[4], c[4]; } pvert;
static pvert *PV; static int npv, cpv;
static void pv(vec3 p, float size, vec3 c, float a) {
    if (npv >= cpv) { cpv = cpv ? cpv * 2 : 4096; PV = realloc(PV, sizeof(pvert) * (size_t)cpv); }
    pvert *v = &PV[npv++];
    v->p[0] = p.x; v->p[1] = p.y; v->p[2] = p.z; v->p[3] = size;
    v->c[0] = c.x; v->c[1] = c.y; v->c[2] = c.z; v->c[3] = a;
}
static void build_particles(void) {
    npv = 0;
    for (int i = 0; i < NMOTES; i++) {
        const mote *m = &G.motes[i];
        float dx = m->x - G.cam.x, dz = m->z - G.cam.z;
        if (dx * dx + dz * dz > 45 * 45) continue;
        float tw = 0.55f + 0.45f * sinf(G.t * 2.0f + m->seed * 40);
        pv(v3(m->x, m->y, m->z), 0.025f + 0.03f * m->seed, v3(1.0f, 0.86f, 0.55f), -(tw * (1.0f - 0.6f * G.dusk)));
    }
    for (int i = 0; i < NSPARK; i++)
        if (G.sp[i].life > 0) pv(G.sp[i].p, 0.07f, v3(2.4f, 1.6f, 0.6f), clampf(G.sp[i].life, 0, 1));
    for (int k = 0; k < NFOOD; k++) {
        const food *f = &G.fd[k];
        if (f->found) continue;
        float dk = sqrtf((f->p.x - G.pos.x) * (f->p.x - G.pos.x) + (f->p.z - G.pos.z) * (f->p.z - G.pos.z));
        float close = 1.0f - smoothstepf(2.0f, SNIFF_R, dk);
        float pulse = 0.5f + 0.5f * sinf(G.t * 3.2f + k);
        pv(v3(f->p.x, f->p.y + 0.25f, f->p.z), 0.7f + 0.3f * pulse * close, v3(1.0f, 0.7f, 0.3f), 0.05f + close * (0.25f + 0.25f * pulse));
        for (int i = 0; i < 5; i++) {
            float ph = G.t * (1.5f + i * 0.4f) + i * 2.1f + k;
            vec3 q = v3(f->p.x + cosf(ph) * 0.3f, f->p.y + 0.15f + 0.3f * (0.5f + 0.5f * sinf(ph * 1.7f)), f->p.z + sinf(ph) * 0.3f);
            pv(q, 0.045f, v3(2.2f, 1.7f, 0.8f), 0.35f + 0.6f * close);
        }
    }
}

/* ------------------------------------------------------------------ */
/* GPU side                                                            */
/* ------------------------------------------------------------------ */
#include "shaders.h"

typedef struct {
    float vp[16], lvp[16], ivp[16];
    float cam[4], sun[4], suncol[4], amb[4], fog[4], shadow[4], kiwi[4], res[4];
} frame_ubo;

static struct {
    int iw, ih, pw, ph;       /* render size; post-pass (volume/bloom) reference size, MGS_POSTH */
    GLuint P_ter, P_terS, P_sol, P_solS, P_fern, P_fernS, P_pts, P_vol, P_vblur, P_sky, P_bri, P_fin, P_flat;
    GLint u_fern_nf, u_fern_pin, u_fernS_nf, u_fernS_pin, u_fin_night, u_flat_screen, u_flat_col;
    GLuint ubo;
    GLuint vaoTer, vboTer, iboTer;
    GLuint vaoStat, vboStat, vaoStatL, vboStatL, iboTerL;
    GLuint vaoDyn, vboDyn, vaoLines, vboLines;
    GLuint vaoT[4], vboT[4], iboT[4]; int nidxT[4];   /* fern templates: ground near/far, tree near/far */
    GLuint vboGF, vboTF;
    GLuint vaoPts, vboPts, vaoEmpty, vaoFlat, vboFlat;
    GLuint texNoise, texNoise2, texHeight;
    GLuint shadowTex, shadowFbo; int shadowSize, shadowDirty;
    GLuint volTex, volFbo, vol2Tex, vol2Fbo, sceneTex, depthTex, sceneFbo, b1Tex, b1Fbo, ldrTex, ldrFbo;
    mat4 vp, lvp;
    plane fr[6];
    long tris, stris;
    vec3 sun;
    int ndraw;
    float hb;
} R;

static const char *GV = "#version 310 es\n", *GS = "#define SHADOW\n";

static GLuint prog(const char *name, const char *vs, const char *fs, int shadow, int lib) {
    const char *v[6], *f[6]; int nv = 0, nf = 0;
    v[nv++] = GV; if (shadow) v[nv++] = GS; v[nv++] = S_common_glsl; v[nv++] = vs; v[nv] = 0;
    f[nf++] = GV; if (shadow) f[nf++] = GS; f[nf++] = S_common_glsl; if (lib == 1) f[nf++] = S_lightlib_glsl; if (lib == 2) f[nf++] = S_post_glsl; f[nf++] = fs; f[nf] = 0;
    return mgs_gl_program(name, v, f);
}

static GLuint tex2d(GLenum ifmt, int w, int h, GLenum fmt, GLenum type, GLenum filt, const void *data) {
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}
static GLuint fbo(GLuint color, GLuint depth) {
    GLuint f; glGenFramebuffers(1, &f); glBindFramebuffer(GL_FRAMEBUFFER, f);
    if (color) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    if (depth) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    if (!color) { GLenum none = GL_NONE; glDrawBuffers(1, &none); glReadBuffer(GL_NONE); }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "understorey: framebuffer incomplete 0x%x\n", st); exit(1); }
    return f;
}

/* tileable 3D value-noise fBm, 64^3: borrowed VRAM in place of any texture file */
static float vlat(int x, int y, int z, int p, uint32_t seed) {
    x &= p - 1; y &= p - 1; z &= p - 1;
    return mgs_hashf(x + z * 131, y + z * 71, seed + (uint32_t)p * 977u);
}
static float vnoise3(float x, float y, float z, int p, uint32_t seed) {
    int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z);
    float fx = x - xi, fy = y - yi, fz = z - zi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
    float c[2][2][2];
    for (int k = 0; k < 2; k++) for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) c[k][j][i] = vlat(xi + i, yi + j, zi + k, p, seed);
    float a = lerpf(lerpf(c[0][0][0], c[0][0][1], fx), lerpf(c[0][1][0], c[0][1][1], fx), fy);
    float b = lerpf(lerpf(c[1][0][0], c[1][0][1], fx), lerpf(c[1][1][0], c[1][1][1], fx), fy);
    return lerpf(a, b, fz);
}
static void make_noise(void) {
    enum { S = 64 };
    uint8_t *d = malloc(S * S * S);
    for (int z = 0; z < S; z++) for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) {
        float v = 0, w = 0.5f, tw = 0;
        for (int o = 0, p = 8; o < 3; o++, p *= 2, w *= 0.6f) {
            float s = (float)p / S;
            v += w * vnoise3(x * s, y * s, z * s, p, 4242u); tw += w;
        }
        v /= tw;
        v = clampf((v - 0.5f) * 2.1f + 0.5f, 0, 1);
        d[(z * S + y) * S + x] = (uint8_t)(v * 255);
    }
    glGenTextures(1, &R.texNoise); glBindTexture(GL_TEXTURE_3D, R.texNoise);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, S, S, S, 0, GL_RED, GL_UNSIGNED_BYTE, d);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT); glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
    free(d);
    /* 2D twin for surfaces: one bilinear fetch instead of a trilinear 3D one */
    enum { S2 = 256 };
    d = malloc(S2 * S2);
    for (int y = 0; y < S2; y++) for (int x = 0; x < S2; x++) {
        float v = 0, w = 0.5f, tw = 0;
        for (int o = 0, p = 8; o < 4; o++, p *= 2, w *= 0.6f) {
            float s = (float)p / S2;
            v += w * vnoise3(x * s, y * s, 0, p, 777u); tw += w;
        }
        v = clampf((v / tw - 0.5f) * 2.1f + 0.5f, 0, 1);
        d[y * S2 + x] = (uint8_t)(v * 255);
    }
    glGenTextures(1, &R.texNoise2); glBindTexture(GL_TEXTURE_2D, R.texNoise2);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, S2, S2, 0, GL_RED, GL_UNSIGNED_BYTE, d);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    free(d);
}

static void solid_attribs(void) {
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(svert), (void *)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, 0, sizeof(svert), (void *)12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, 0, sizeof(svert), (void *)24);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(svert), (void *)32);
}

static void make_template(int k, int nf, int seg) {
    int nv = nf * (seg + 1) * 3;
    float *v = malloc(sizeof(float) * 3 * nv); uint16_t *ix = malloc(sizeof(uint16_t) * nf * seg * 12);
    int q = 0, n = 0;
    for (int f = 0; f < nf; f++)
        for (int r = 0; r <= seg; r++)
            for (int c = 0; c < 3; c++) { v[q++] = f; v[q++] = (float)r / seg; v[q++] = c - 1; }
    for (int f = 0; f < nf; f++)
        for (int r = 0; r < seg; r++)
            for (int c = 0; c < 2; c++) {
                int a = (f * (seg + 1) + r) * 3 + c, b = a + 1, d = a + 3, e = d + 1;
                ix[n++] = a; ix[n++] = d; ix[n++] = b; ix[n++] = b; ix[n++] = d; ix[n++] = e;
            }
    glGenVertexArrays(1, &R.vaoT[k]); glBindVertexArray(R.vaoT[k]);
    glGenBuffers(1, &R.vboT[k]); glBindBuffer(GL_ARRAY_BUFFER, R.vboT[k]); glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 3 * nv, v, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, 0, 12, 0);
    glGenBuffers(1, &R.iboT[k]); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, R.iboT[k]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(uint16_t) * n, ix, GL_STATIC_DRAW);
    glEnableVertexAttribArray(1); glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2); glVertexAttribDivisor(2, 1);
    R.nidxT[k] = n;
    glBindVertexArray(0);
    free(v); free(ix);
}

static void upload_world(void) {
    glBindBuffer(GL_ARRAY_BUFFER, R.vboTer); glBufferData(GL_ARRAY_BUFFER, sizeof(tvert) * NG * NG, TV, GL_STATIC_DRAW);
    glBindVertexArray(R.vaoTer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, R.iboTer); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(uint32_t) * N * N * 6, TI, GL_STATIC_DRAW);
    glBindVertexArray(0);
    if (!R.iboTerL) glGenBuffers(1, &R.iboTerL);
    glBindBuffer(GL_COPY_WRITE_BUFFER, R.iboTerL); glBufferData(GL_COPY_WRITE_BUFFER, sizeof(uint32_t) * N * N * 6 / 4, TIL, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, R.vboStat); glBufferData(GL_ARRAY_BUFFER, sizeof(svert) * (size_t)STAT.n, STAT.v, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, R.vboStatL); glBufferData(GL_ARRAY_BUFFER, sizeof(svert) * (size_t)STATL.n, STATL.v, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, R.vboGF); glBufferData(GL_ARRAY_BUFFER, sizeof(finst) * (size_t)(ngf ? ngf : 1), GF, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, R.vboTF); glBufferData(GL_ARRAY_BUFFER, sizeof(finst) * (size_t)(ntf ? ntf : 1), TF, GL_STATIC_DRAW);
    /* height + hollowness for the mist */
    float *hm = malloc(sizeof(float) * 2 * NG * NG);
    for (int k = 0; k < NG * NG; k++) { hm[2 * k] = HGT[k]; hm[2 * k + 1] = HOL[k]; }
    if (!R.texHeight) R.texHeight = tex2d(GL_RG16F, NG, NG, GL_RG, GL_FLOAT, GL_LINEAR, hm);
    else { glBindTexture(GL_TEXTURE_2D, R.texHeight); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, NG, NG, GL_RG, GL_FLOAT, hm); }
    free(hm);
    R.shadowDirty = 1;
}

static void gpu_init(int iw, int ih) {
    R.iw = iw; R.ih = ih;
    R.ph = mgs_env_int("MGS_POSTH", 270);       /* mist and bloom buffers stay at 270-line size (look and cost) */ R.pw = iw * R.ph / ih;
    R.P_ter = prog("terrain", S_terrain_vs, S_terrain_fs, 0, 1);
    R.P_terS = prog("terrain-shadow", S_terrain_vs, S_terrain_fs, 1, 0);
    R.P_sol = prog("solid", S_solid_vs, S_solid_fs, 0, 1);
    R.P_solS = prog("solid-shadow", S_solid_vs, S_solid_fs, 1, 0);
    R.P_fern = prog("fern", S_fern_vs, S_fern_fs, 0, 1);
    R.P_fernS = prog("fern-shadow", S_fern_vs, S_fern_fs, 1, 0);
    R.P_pts = prog("points", S_points_vs, S_points_fs, 0, 0);
    R.P_vol = prog("volume", S_quad_vs, S_vol_fs, 0, 0);
    R.P_sky = prog("sky", S_sky_vs, S_sky_fs, 0, 0);
    R.P_vblur = prog("vblur", S_quad_vs, S_vblur_fs, 0, 2);
    R.P_bri = prog("bright", S_quad_vs, S_bright_fs, 0, 2);
    R.P_fin = prog("final", S_quad_vs, S_final_fs, 0, 2);
    R.P_flat = prog("flat", S_flat_vs, S_flat_fs, 0, 0);
    R.u_fern_nf = glGetUniformLocation(R.P_fern, "uNF"); R.u_fern_pin = glGetUniformLocation(R.P_fern, "uPin");
    R.u_fernS_nf = glGetUniformLocation(R.P_fernS, "uNF"); R.u_fernS_pin = glGetUniformLocation(R.P_fernS, "uPin");
    
    R.u_fin_night = glGetUniformLocation(R.P_fin, "uNight");
    R.u_flat_screen = glGetUniformLocation(R.P_flat, "uScreen"); R.u_flat_col = glGetUniformLocation(R.P_flat, "uCol");

    glGenBuffers(1, &R.ubo); glBindBuffer(GL_UNIFORM_BUFFER, R.ubo);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(frame_ubo), 0, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, R.ubo);

    glGenVertexArrays(1, &R.vaoTer); glBindVertexArray(R.vaoTer);
    glGenBuffers(1, &R.vboTer); glBindBuffer(GL_ARRAY_BUFFER, R.vboTer);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(tvert), (void *)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, 0, sizeof(tvert), (void *)12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, 0, sizeof(tvert), (void *)24);
    glGenBuffers(1, &R.iboTer); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, R.iboTer);
    glGenVertexArrays(1, &R.vaoStat); glBindVertexArray(R.vaoStat);
    glGenBuffers(1, &R.vboStat); glBindBuffer(GL_ARRAY_BUFFER, R.vboStat); solid_attribs();
    glGenVertexArrays(1, &R.vaoStatL); glBindVertexArray(R.vaoStatL);
    glGenBuffers(1, &R.vboStatL); glBindBuffer(GL_ARRAY_BUFFER, R.vboStatL); solid_attribs();
    glGenVertexArrays(1, &R.vaoDyn); glBindVertexArray(R.vaoDyn);
    glGenBuffers(1, &R.vboDyn); glBindBuffer(GL_ARRAY_BUFFER, R.vboDyn); solid_attribs();
    glGenVertexArrays(1, &R.vaoLines); glBindVertexArray(R.vaoLines);
    glGenBuffers(1, &R.vboLines); glBindBuffer(GL_ARRAY_BUFFER, R.vboLines); solid_attribs();
    glGenVertexArrays(1, &R.vaoPts); glBindVertexArray(R.vaoPts);
    glGenBuffers(1, &R.vboPts); glBindBuffer(GL_ARRAY_BUFFER, R.vboPts);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, 0, sizeof(pvert), (void *)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, 0, sizeof(pvert), (void *)16);
    glGenVertexArrays(1, &R.vaoFlat); glBindVertexArray(R.vaoFlat);
    glGenBuffers(1, &R.vboFlat); glBindBuffer(GL_ARRAY_BUFFER, R.vboFlat);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, 0, 20, 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, 0, 20, (void *)8);
    glGenVertexArrays(1, &R.vaoEmpty);
    glBindVertexArray(0);
    glGenBuffers(1, &R.vboGF); glGenBuffers(1, &R.vboTF);
    make_template(0, 7, 4); make_template(1, 7, 2); make_template(2, 9, 4); make_template(3, 9, 2);
    make_noise();

    R.shadowSize = mgs_env_int("MGS_SHADOW", 512);      /* 512: the shadow pass is fill-bound; frees ~4 ms for the higher render size */
    R.shadowTex = tex2d(GL_DEPTH_COMPONENT24, R.shadowSize, R.shadowSize, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, GL_LINEAR, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    R.shadowFbo = fbo(0, R.shadowTex);
    R.sceneTex = tex2d(GL_R11F_G11F_B10F, iw, ih, GL_RGB, GL_HALF_FLOAT, GL_LINEAR, 0);
    R.depthTex = tex2d(GL_DEPTH_COMPONENT24, iw, ih, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, GL_NEAREST, 0);
    R.sceneFbo = fbo(R.sceneTex, R.depthTex);
    R.volTex = tex2d(GL_RGBA16F, R.pw / 3, R.ph / 3, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, 0); R.volFbo = fbo(R.volTex, 0);
    R.vol2Tex = tex2d(GL_RGBA16F, R.pw / 3, R.ph / 3, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, 0); R.vol2Fbo = fbo(R.vol2Tex, 0);
    R.b1Tex = tex2d(GL_R11F_G11F_B10F, R.pw / 4, R.ph / 4, GL_RGB, GL_HALF_FLOAT, GL_LINEAR, 0); R.b1Fbo = fbo(R.b1Tex, 0);
    R.ldrTex = tex2d(GL_RGBA8, iw, ih, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST, 0); R.ldrFbo = fbo(R.ldrTex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/* ---- per-cell culling and contiguous runs ---- */
static unsigned char VIS[NC * NC], VIS2[NC * NC];
static vec3 cell_center(int c, float *rad) {
    float x = (c % NC + 0.5f) * CS - EXT, z = (c / NC + 0.5f) * CS - EXT;
    float g = gh(x, z);
    *rad = sqrtf(2 * (CS * 0.5f) * (CS * 0.5f) + (cellTop[c] - g) * (cellTop[c] - g) * 0.25f) + 2;
    return v3(x, (g + cellTop[c]) * 0.5f, z);
}
static void cull_view(unsigned char *vis, float maxd, float lo, float hi_r_extra) {
    for (int c = 0; c < NC * NC; c++) {
        float r; vec3 ctr = cell_center(c, &r); r += hi_r_extra;
        float dx = ctr.x - G.cam.x, dz = ctr.z - G.cam.z, d = sqrtf(dx * dx + dz * dz);
        vis[c] = d - r < maxd && d + r >= lo && sphere_in_frustum(R.fr, ctr, r);
    }
}
static void cull_shadow(unsigned char *vis, vec3 around, float maxd) {
    for (int c = 0; c < NC * NC; c++) {
        float r; vec3 ctr = cell_center(c, &r);
        vec4 p = m4_xform(&R.lvp, ctr);
        float hb = R.hb, rn = r / hb;
        float dx = ctr.x - around.x, dz = ctr.z - around.z;
        vis[c] = fabsf(p.x) < 1 + rn && fabsf(p.y) < 1 + rn && (maxd <= 0 || dx * dx + dz * dz < (maxd + r) * (maxd + r));
    }
}
typedef void (*runfn)(int first, int count, int k);
static void runs(const int *first, const int *count, const unsigned char *vis, runfn fn, int k) {
    int rf = -1, rn = 0;
    for (int c = 0; c < NC * NC; c++) {
        if (!vis[c] || !count[c]) continue;
        if (rf >= 0 && rf + rn == first[c]) rn += count[c];
        else { if (rf >= 0) fn(rf, rn, k); rf = first[c]; rn = count[c]; }
    }
    if (rf >= 0) fn(rf, rn, k);
}
static long *g_tri_acc;
static void draw_stat(int first, int count, int k) { (void)k; glDrawArrays(GL_TRIANGLES, first, count); *g_tri_acc += count / 3; R.ndraw++; }
static GLuint g_inst_vbo;
static void draw_ferns(int first, int count, int k) {
    glBindBuffer(GL_ARRAY_BUFFER, g_inst_vbo);
    glVertexAttribPointer(1, 4, GL_FLOAT, 0, sizeof(finst), (void *)(size_t)(first * sizeof(finst)));
    glVertexAttribPointer(2, 4, GL_FLOAT, 0, sizeof(finst), (void *)(size_t)(first * sizeof(finst) + 16));
    glDrawElementsInstanced(GL_TRIANGLES, R.nidxT[k], GL_UNSIGNED_SHORT, 0, count);
    *g_tri_acc += (long)count * R.nidxT[k] / 3; R.ndraw++;
}
static void draw_terrain_chunks(int shadow) {
    glBindVertexArray(R.vaoTer);
    for (int lod = 0; lod < 2; lod++) {
        if (shadow && !lod) continue;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lod ? R.iboTerL : R.iboTer);
        int per = lod ? 384 : 1536, rf = -1, rn = 0;
        for (int c = 0; c < TCH * TCH; c++) {
            float cx = ((c % TCH) + 0.5f) * 16 * CELL - EXT, cz = ((c / TCH) + 0.5f) * 16 * CELL - EXT;
            float cy = (chunkMin[c] + chunkMax[c]) * 0.5f, r = 16 * CELL * 0.75f + (chunkMax[c] - chunkMin[c]) * 0.5f;
            int v;
            if (shadow) { vec4 p = m4_xform(&R.lvp, v3(cx, cy, cz)); v = fabsf(p.x) < 1 + r / R.hb && fabsf(p.y) < 1 + r / R.hb; }
            else {
                float dx = cx - G.cam.x, dz = cz - G.cam.z, d = sqrtf(dx * dx + dz * dz);
                v = d < 200 + r && sphere_in_frustum(R.fr, v3(cx, cy, cz), r) && (lod ? d >= 45 : d < 45);
            }
            if (!v) continue;
            int first = c * per;
            if (rf >= 0 && rf + rn == first) rn += per;
            else { if (rf >= 0) { glDrawElements(GL_TRIANGLES, rn, GL_UNSIGNED_INT, (void *)(size_t)(rf * 4)); *g_tri_acc += rn / 3; R.ndraw++; } rf = first; rn = per; }
        }
        if (rf >= 0) { glDrawElements(GL_TRIANGLES, rn, GL_UNSIGNED_INT, (void *)(size_t)(rf * 4)); *g_tri_acc += rn / 3; R.ndraw++; }
    }
    glBindVertexArray(0);
}

static void fern_pass(int shadow) {
    GLuint p = shadow ? R.P_fernS : R.P_fern;
    GLint unf = shadow ? R.u_fernS_nf : R.u_fern_nf, upin = shadow ? R.u_fernS_pin : R.u_fern_pin;
    glUseProgram(p);
    /* ground ferns */
    glUniform1f(unf, 7); glUniform1f(upin, 17);
    g_inst_vbo = R.vboGF;
    if (shadow) {
        cull_shadow(VIS, G.pos, 9);
        glBindVertexArray(R.vaoT[1]); runs(gfFirst, gfCount, VIS, draw_ferns, 1);
    } else {
        cull_view(VIS, 9, 0, 0);  glBindVertexArray(R.vaoT[0]); runs(gfFirst, gfCount, VIS, draw_ferns, 0);
        cull_view(VIS2, 36, 9, 0);
        for (int c = 0; c < NC * NC; c++) if (VIS[c]) VIS2[c] = 0;
        glBindVertexArray(R.vaoT[1]); runs(gfFirst, gfCount, VIS2, draw_ferns, 1);
    }
    /* tree-fern crowns */
    glUniform1f(unf, 9); glUniform1f(upin, 21);
    g_inst_vbo = R.vboTF;
    if (shadow) {
        cull_shadow(VIS, G.pos, 30);
        glBindVertexArray(R.vaoT[3]); runs(tfFirst, tfCount, VIS, draw_ferns, 3);
    } else {
        cull_view(VIS, 16, 0, 0);  glBindVertexArray(R.vaoT[2]); runs(tfFirst, tfCount, VIS, draw_ferns, 2);
        cull_view(VIS2, 72, 16, 0);
        for (int c = 0; c < NC * NC; c++) if (VIS[c]) VIS2[c] = 0;
        glBindVertexArray(R.vaoT[3]); runs(tfFirst, tfCount, VIS2, draw_ferns, 3);
    }
}

static sbuf DYN;
static float g_cam_close = 0;          /* >0: portrait camera on the kiwi */

static void quad_pass(void) { glBindVertexArray(R.vaoEmpty); glDrawArrays(GL_TRIANGLES, 0, 3); }

static float HUDV[16 * 6 * 5]; static int nhud;
static void hud_rect(float x, float y, float w, float h, uint32_t col) {
    float xs[6] = { x, x + w, x, x + w, x + w, x }, ys[6] = { y, y, y + h, y, y + h, y + h };
    for (int i = 0; i < 6 && nhud < 16 * 6; i++, nhud++) {
        float *v = &HUDV[nhud * 5];
        v[0] = xs[i]; v[1] = ys[i]; v[2] = ((col >> 16) & 255) / 255.0f; v[3] = ((col >> 8) & 255) / 255.0f; v[4] = (col & 255) / 255.0f;
    }
}

static void gl_render(void) {
    R.tris = R.stris = 0; R.ndraw = 0;
    float dusk = G.dusk;
    /* the sun sinks and warms through the afternoon */
    float el = lerpf(0.50f, 0.13f, dusk);
    float hx = -0.45f, hz = -0.64f, hl = sqrtf(hx * hx + hz * hz); hx /= hl; hz /= hl;
    R.sun = v3(hx * cosf(el), sinf(el), hz * cosf(el));
    G.sun = R.sun;
    float dk = smoothstepf(0.35f, 0.95f, dusk), night = smoothstepf(0.85f, 1.0f, dusk);
    vec3 sc = v3_lerp(v3(3.4f, 2.75f, 1.9f), v3(1.7f, 0.75f, 0.32f), dk);
    sc = v3_scale(sc, 1.0f - 0.92f * night);
    vec3 amb = v3_lerp(v3(0.15f, 0.21f, 0.19f), v3(0.05f, 0.06f, 0.11f), smoothstepf(0.5f, 1.0f, dusk));
    vec3 fogc = v3_lerp(v3(0.16f, 0.21f, 0.17f), v3(0.05f, 0.05f, 0.09f), smoothstepf(0.5f, 1.0f, dusk));
    float mistamt = 0.45f + 0.75f * powf(fabsf(2 * dusk - 1), 1.5f);

    vec3 cam = G.cam, look = G.look;
    if (g_cam_close > 0) {
        float a = G.yaw + 0.85f;
        cam = v3(G.pos.x + sinf(a) * g_cam_close, G.pos.y + 0.42f, G.pos.z + cosf(a) * g_cam_close);
        float gy = gh(cam.x, cam.z) + 0.3f; if (cam.y < gy) cam.y = gy;
        look = v3(G.pos.x + sinf(G.yaw) * 0.25f, G.pos.y + 0.30f, G.pos.z + cosf(G.yaw) * 0.25f);
    }
    float aspect = (float)R.iw / R.ih;
    mat4 proj = m4_perspective(FOV, aspect, 0.12f, 500.0f);
    mat4 view = m4_look_at(cam, look, v3(0, 1, 0));
    R.vp = m4_mul(proj, view);
    m4_frustum(&R.vp, R.fr);
    vec3 savecam = G.cam; G.cam = cam;          /* culling helpers read G.cam */

    /* shadow map: 72 m box around the kiwi, nudged ahead of the camera, texel-snapped */
    float hb = R.hb = 30.0f;
    vec3 fwd = v3_norm(v3(look.x - cam.x, 0, look.z - cam.z));
    vec3 ctr = v3(G.pos.x + fwd.x * 13, G.pos.y, G.pos.z + fwd.z * 13);
    mat4 lview = m4_look_at(v3_add(ctr, v3_scale(R.sun, 150)), ctr, v3(0, 1, 0));
    mat4 lproj = m4_ortho(-hb, hb, -hb, hb, 1.0f, 320.0f);
    R.lvp = m4_mul(lproj, lview);
    {
        vec4 o = m4_xform(&R.lvp, v3(0, 0, 0));
        float half = R.shadowSize * 0.5f;
        float sx = roundf(o.x * half) / half - o.x, sy = roundf(o.y * half) / half - o.y;
        R.lvp.m[12] += sx; R.lvp.m[13] += sy;
    }
    /* Sun map is redrawn every frame. Updating it on alternate frames made
     * V3D's sampler2DShadow return 1.0 on the skipped frame (the depth store
     * did not remain sampleable), which wiped the shadows and flooded the
     * volumetric shafts — a white 30 Hz flicker on screen and in captures. */

    frame_ubo u; memset(&u, 0, sizeof u);
    memcpy(u.vp, R.vp.m, 64); memcpy(u.lvp, R.lvp.m, 64);
    mat4 ivp = m4_inverse(R.vp); memcpy(u.ivp, ivp.m, 64);
    u.cam[0] = cam.x; u.cam[1] = cam.y; u.cam[2] = cam.z; u.cam[3] = G.t;
    u.sun[0] = R.sun.x; u.sun[1] = R.sun.y; u.sun[2] = R.sun.z; u.sun[3] = dusk;
    u.suncol[0] = sc.x; u.suncol[1] = sc.y; u.suncol[2] = sc.z; u.suncol[3] = mistamt;
    u.amb[0] = amb.x; u.amb[1] = amb.y; u.amb[2] = amb.z; u.amb[3] = 1.0f;
    u.fog[0] = fogc.x; u.fog[1] = fogc.y; u.fog[2] = fogc.z; u.fog[3] = 0.007f;
    static int fcount; fcount++;
    u.shadow[0] = 1.0f / R.shadowSize; u.shadow[1] = hb; u.shadow[2] = (float)(fcount % 64);
    u.kiwi[0] = G.pos.x; u.kiwi[1] = G.pos.y; u.kiwi[2] = G.pos.z; u.kiwi[3] = G.probe;
    u.res[0] = R.iw; u.res[1] = R.ih; u.res[2] = proj.m[5]; u.res[3] = EXT;
    glBindBuffer(GL_UNIFORM_BUFFER, R.ubo); glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof u, &u);

    /* dynamic geometry: kiwi, kai mounds */
    DYN.n = 0;
    build_kiwi(&DYN, &KL, G.pos, G.yaw, G.step, G.speed, G.probe);
    int nk = DYN.n;
    build_mounds(&DYN);
    glBindBuffer(GL_ARRAY_BUFFER, R.vboDyn); glBufferData(GL_ARRAY_BUFFER, sizeof(svert) * (size_t)DYN.n, DYN.v, GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, R.vboLines); glBufferData(GL_ARRAY_BUFFER, sizeof(svert) * (size_t)KL.n, KL.v, GL_STREAM_DRAW);

    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_3D, R.texNoise);
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, R.texNoise2);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, 0);

    mgs_gl_linewidth(R.ih / 270.0f);
    mgs_gl_mark(0);
    /* ---- pass 1: sun shadow map ---- */
    g_tri_acc = &R.stris;
    glBindFramebuffer(GL_FRAMEBUFFER, R.shadowFbo);
    glViewport(0, 0, R.shadowSize, R.shadowSize);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(2.5f, 6.0f);
    {
        glUseProgram(R.P_terS); draw_terrain_chunks(1);
        glUseProgram(R.P_solS); glBindVertexArray(R.vaoStatL);
        cull_shadow(VIS, G.pos, 0); runs(statLFirst, statLCount, VIS, draw_stat, 0);
        glBindVertexArray(R.vaoDyn); glDrawArrays(GL_TRIANGLES, 0, nk); R.stris += nk / 3;
        fern_pass(1);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);

    mgs_gl_mark(1);
    /* ---- pass 2: the forest, lit per pixel, into a small HDR target ---- */
    g_tri_acc = &R.tris;
    glBindFramebuffer(GL_FRAMEBUFFER, R.sceneFbo);
    glViewport(0, 0, R.iw, R.ih);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, R.shadowTex);
    glUseProgram(R.P_sol);
    glBindVertexArray(R.vaoDyn); glDrawArrays(GL_TRIANGLES, 0, DYN.n); R.tris += DYN.n / 3;      /* kiwi first: occludes most */
    glBindVertexArray(R.vaoLines); glDrawArrays(GL_LINES, 0, KL.n);
    glBindVertexArray(R.vaoStat);
    {
        cull_view(VIS, 40, 0, 0); runs(statFirst, statCount, VIS, draw_stat, 0);
        cull_view(VIS2, 135, 40, 0);
        for (int c = 0; c < NC * NC; c++) if (VIS[c]) VIS2[c] = 0;
        glBindVertexArray(R.vaoStatL); runs(statLFirst, statLCount, VIS2, draw_stat, 0);
    }
    fern_pass(0);
    glUseProgram(R.P_ter); draw_terrain_chunks(0);
    /* sky through the gaps: only where nothing was drawn */
    glDepthFunc(GL_LEQUAL); glDepthMask(GL_FALSE);
    glUseProgram(R.P_sky); quad_pass();
    glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
    /* particles: additive, depth-tested */
    build_particles();
    glUseProgram(R.P_pts);
    glBindVertexArray(R.vaoPts); glBindBuffer(GL_ARRAY_BUFFER, R.vboPts);
    glBufferData(GL_ARRAY_BUFFER, sizeof(pvert) * (size_t)npv, PV, GL_STREAM_DRAW);
    glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); glDepthMask(GL_FALSE);
    glDrawArrays(GL_POINTS, 0, npv);
    glDepthMask(GL_TRUE); glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);

    mgs_gl_mark(2);
    /* ---- pass 3: haze, mist pockets and god rays at 1/3 res, softened ---- */
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D, R.depthTex);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, R.texHeight);
    glViewport(0, 0, R.pw / 3, R.ph / 3);
    glBindFramebuffer(GL_FRAMEBUFFER, R.volFbo);
    glUseProgram(R.P_vol); quad_pass();
    glBindFramebuffer(GL_FRAMEBUFFER, R.vol2Fbo);
    glUseProgram(R.P_vblur);
    glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_2D, R.volTex); quad_pass();
    glBindTexture(GL_TEXTURE_2D, R.vol2Tex);
    mgs_gl_mark(3);
    /* ---- pass 4: bloom at quarter res from the fogged frame ---- */
    {
    glViewport(0, 0, R.pw / 4, R.ph / 4);
    glBindFramebuffer(GL_FRAMEBUFFER, R.b1Fbo);
    glUseProgram(R.P_bri);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, R.sceneTex); quad_pass(); }
    mgs_gl_mark(4);
    /* ---- pass 5: composite + tone map + grade into the chunky LDR frame, then the HUD ---- */
    glViewport(0, 0, R.iw, R.ih);
    glBindFramebuffer(GL_FRAMEBUFFER, R.ldrFbo);     /* always the LDR target: GL framebuffers are bottom-up, the scanout is top-down, present() flips */
    glUseProgram(R.P_fin);
    glUniform1f(R.u_fin_night, dusk > 0.85f ? (dusk - 0.85f) / 0.15f * 0.45f : 0.0f);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, R.sceneTex);
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, R.b1Tex);
    quad_pass();
    if (!G.nohud) {
        glUseProgram(R.P_flat); glUniform2f(R.u_flat_screen, R.iw, R.ih);
        glBindVertexArray(R.vaoFlat); glBindBuffer(GL_ARRAY_BUFFER, R.vboFlat); nhud = 0;
        float s = R.ih / 270.0f; if (s < 1) s = 1;      /* HUD scales with the render height */
        for (int k = 0; k < NFOOD; k++) {
            int x = (6 + k * 8) * s, y = 6 * s;
            uint32_t col = k < G.nfound ? 0xF2E2B0 : 0x3A4A36;
            hud_rect(x + s, y, 3 * s, 6 * s, col); hud_rect(x, y + s, 5 * s, 4 * s, col);
        }
        int bw = 40 * s, x0 = R.iw - (6 + 40) * s, y0 = 7 * s;
        hud_rect(x0, y0, bw, 3 * s, 0x2A3426);
        hud_rect(x0, y0, (int)(bw * (1.0f - G.dusk)), 3 * s, G.dusk > 0.75f ? 0xE0703A : 0xF0C860);
        glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 5 * nhud, HUDV, GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, nhud);
    }
    G.cam = savecam;
}

/* GL framebuffers are bottom-up (row 0 = bottom); a scanout buffer is read top-down (row 0 = top). Drawing
   into the scanout FBO therefore shows the picture upside down, so the frame is copied in with a flipped blit
   (the readback path flips on its own, which is why captures never showed it). */
static void present(mgs_gl *g) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, R.ldrFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mgs_gl_target(g));
    glViewport(0, 0, g->w, g->h);
    int s = g->h / R.ih; if (s < 1) s = 1;
    if (R.iw * s > g->w) s = g->w / R.iw;
    int ox = (g->w - R.iw * s) / 2, oy = (g->h - R.ih * s) / 2;
    if (ox || oy || R.iw * s != g->w || R.ih * s != g->h) { glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); }
    glBlitFramebuffer(0, 0, R.iw, R.ih, ox, oy + R.ih * s, ox + R.iw * s, oy, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    mgs_gl_swap(g);
}

static uint8_t *read_frame(void) {
    static uint8_t *rgba, *rgb;
    if (!rgba) { rgba = malloc((size_t)R.iw * R.ih * 4); rgb = malloc((size_t)R.iw * R.ih * 3); }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, R.ldrFbo);
    glReadPixels(0, 0, R.iw, R.ih, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    for (int y = 0; y < R.ih; y++) {
        const uint8_t *s = rgba + (size_t)(R.ih - 1 - y) * R.iw * 4;
        uint8_t *d = rgb + (size_t)y * R.iw * 3;
        for (int x = 0; x < R.iw; x++) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d += 3; s += 4; }
    }
    return rgb;
}
static int save_ppm(const char *path) {
    uint8_t *rgb = read_frame();
    FILE *f = fopen(path, "wb"); if (!f) { perror(path); return -1; }
    fprintf(f, "P6\n%d %d\n255\n", R.iw, R.ih);
    fwrite(rgb, 3, (size_t)R.iw * R.ih, f); fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ */
/* main loop: fixed 60 Hz logic, vsynced presentation                  */
/* ------------------------------------------------------------------ */
static int g_hold;
static volatile sig_atomic_t g_quit;
#ifdef UNDERSTOREY_SOUND
#include "sound.c"
static FILE *g_wav; static long g_wavn;
static void wav_hdr(FILE *f, long frames) {
    uint32_t db = (uint32_t)frames * 4, h[11] = { 0x46464952u, 36 + db, 0x45564157u, 0x20746d66u, 16, 0x00020001u, MGS_SR, MGS_SR * 4, 0x00100004u, 0x61746164u, db };
    fseek(f, 0, SEEK_SET); fwrite(h, 4, 11, f);
}
static void snd_step(void) {
    snd_frame();
    if (g_wav) { int16_t b[800 * 2]; mgs_audio_render(b, 800); fwrite(b, 4, 800, g_wav); g_wavn += 800; }
}
#else
static void snd_step(void) {}
#endif
static void on_quit(int s) { (void)s; g_quit = 1; }
static void on_crash(int s) { mgs_gl_emergency(); signal(s, SIG_DFL); raise(s); }

int main(int argc, char **argv) {
    glopts o; memset(&o, 0, sizeof o);
    mgs_gl_set_default_res(544, 306);      /* built-in render size (MGS_RES overrides; --height restores the old 270-line behaviour) */
    o.ih = 270; o.shot_frame = 120; o.burst = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : 0;
        if (!strcmp(a, "--headless")) o.headless = 1;
        else if (!strcmp(a, "--height") && v) { o.ih = atoi(v); mgs_gl_set_default_res(0, 0); i++; }
        else if (!strcmp(a, "--seconds") && v) { o.seconds = atof(v); i++; }
        else if (!strcmp(a, "--shot") && v) { o.shot = v; i++; }
        else if (!strcmp(a, "--shot-frame") && v) { o.shot_frame = atoi(v); i++; }
        else if (!strcmp(a, "--burst") && v) { o.burst = atoi(v); i++; }
        else if (!strcmp(a, "--raw") && v) { o.raw = v; i++; }
        else if (!strcmp(a, "--bench")) o.bench = 1;
        else if (!strcmp(a, "--hold")) g_hold = 1;
#ifdef UNDERSTOREY_SOUND
        else if (!strcmp(a, "--wav") && v) { g_wav = fopen(v, "wb"); if (g_wav) wav_hdr(g_wav, 0); i++; }
#endif
        else if (!strcmp(a, "--ferns") && v) { g_extra = atoi(v); i++; }
        else if (!strcmp(a, "--kiwi-cam") && v) { g_cam_close = (float)atof(v); i++; }
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            printf("usage: %s [--headless] [--seconds S] [--shot out.ppm|DIR] [--shot-frame N] [--burst K]\n"
                   "          [--height H] (MGS_RES=WxH, MGS_SHADOW=N, MGS_POSTH=N override the defaults) [--raw out.rgb] [--wav out.wav] [--bench] [--ferns N] [--kiwi-cam DIST]\n", argv[0]);
            return 0;
        }
    }
    signal(SIGINT, on_quit); signal(SIGTERM, on_quit); signal(SIGHUP, on_quit);
    signal(SIGSEGV, on_crash); signal(SIGABRT, on_crash); signal(SIGFPE, on_crash);
    setvbuf(stdout, 0, _IOLBF, 0);

    mgs_gl g;
    int ew = 0, eh = 0, envres = mgs_gl_env_res(&ew, &eh);      /* MGS_RES=WxH overrides --height */
    if (envres) o.ih = eh;
    if (mgs_gl_open(&g, o.headless, o.ih)) return 1;
    int ih = o.ih, iw = ih * 16 / 9;
    if (!o.headless && g.h > 0) iw = (int)((float)ih * g.w / g.h + 0.5f) & ~1;
    if (o.headless && envres) iw = ew;

    G.w = iw; G.h = ih;
    G.rng = 0x5EED1234u;
    G.seed = 20261204u;
    if (getenv("UNDERSTOREY_SEED")) G.seed = (uint32_t)strtoul(getenv("UNDERSTOREY_SEED"), 0, 10);
    G.nohud = getenv("UNDERSTOREY_NOHUD") && atoi(getenv("UNDERSTOREY_NOHUD"));
    G.sun = v3_norm(v3(-0.45f, 0.62f, -0.64f));
    gl_build_world();
    gpu_init(iw, ih);
    upload_world();
    printf("understorey: %dx%d -> %dx%d. Left stick move, A probe, right stick look, Back, Guide or Esc quits\n",
           iw, ih, o.headless ? iw : g.w, o.headless ? ih : g.h);

    mgs_input in; memset(&in, 0, sizeof in);
    if (!o.headless) mgs_input_init(&in);
#ifdef UNDERSTOREY_SOUND
    if (!o.headless || g_wav) snd_start(!o.headless);
    printf("understorey: procedural sound %s (Start toggles mute; MGS_VOLUME=0..4, MGS_MUTE=1)\n", SG.on ? "on" : "off");
#endif
    FILE *raw = o.raw ? fopen(o.raw, "wb") : 0;
    uint32_t seed_seen = G.seed;
    const double DT = 1.0 / 60.0;
    { long sk = mgs_env_int("MGS_SKIP", 0); mgs_input z; memset(&z, 0, sizeof z); for (long i = 0; i < sk; i++) update(0, &z, (float)DT); }   /* fast-forward the demo to a chosen scene */
    double start = now_s(), prev = start, acc = 0, stat_t = start, rsum = 0, rmax = 0;
    long frame = 0, sframes = 0;
    long tri_sum = 0, stri_sum = 0;
    while (!g_quit && !in.quit) {
        double now = now_s();
        if (o.headless) acc += DT;
        else { double d = now - prev; acc += d > 0.25 ? 0.25 : d; }
        prev = now;
        if (!o.headless) mgs_input_poll(&in, now);
        int stepped = 0;
        if (g_hold && o.shot && frame > o.shot_frame) acc = 0;     /* --hold: freeze the game after the shot frame so the screen can be compared with it */
        while (acc >= DT) { update(0, &in, (float)DT); snd_step(); acc -= DT; stepped = 1; }
#ifdef UNDERSTOREY_SOUND
        if (in.pressed & MGS_START) mgs_audio_toggle_mute();
#endif
        if (stepped) mgs_input_clear_pressed(&in);
        if (G.seed != seed_seen) {        /* the game started a new afternoon: rebuild the GPU forest */
            seed_seen = G.seed;
            place_extra_ferns(G.seed, g_extra); build_terrain_mesh(); build_static(); upload_world();
            prev = now_s(); acc = 0;
        }
        double r0 = now_s();
        gl_render(); mgs_gl_mark(5);
        if (o.bench) glFinish();
        double rms = (now_s() - r0) * 1000;
        rsum += rms; if (rms > rmax) rmax = rms;
        tri_sum += R.tris; stri_sum += R.stris;
        if (o.shot) {
            size_t len = strlen(o.shot);
            int ppm = len > 4 && !strcmp(o.shot + len - 4, ".ppm");
            if (ppm ? frame == o.shot_frame : (frame >= o.shot_frame && frame < o.shot_frame + o.burst)) {
                char path[512];
                if (ppm) snprintf(path, sizeof path, "%s", o.shot);
                else snprintf(path, sizeof path, "%s/frame_%05ld.ppm", o.shot, frame);
                if (save_ppm(path) == 0 && (ppm || frame == o.shot_frame)) printf("screenshot: %s (frame %ld, %dx%d)\n", path, frame, iw, ih);
            }
        }
        if (raw) fwrite(read_frame(), 3, (size_t)iw * ih, raw);
        if (!o.headless) present(&g);
        mgs_gl_tick();
#ifdef UNDERSTOREY_SOUND
        if (o.headless && getenv("UNDERSTOREY_PACE_MS")) usleep((useconds_t)(atoi(getenv("UNDERSTOREY_PACE_MS")) * 1000));  /* gentle on a shared GPU */
#endif
        frame++; sframes++;
        double t = now_s();
        if (t - stat_t >= 2.0) {
            printf("understorey: %.1f fps, cpu+submit %.2f ms avg / %.2f max, %ld tris (+%ld shadow), %d draws, pad %s\n",
                   sframes / (t - stat_t), rsum / sframes, rmax, tri_sum / sframes, stri_sum / sframes, R.ndraw,
                   in.pad_connected ? in.pad_name : "none (demo autopilot)");
            if (!o.headless) { printf("  (vsync wait %.2f ms)\n", g.wait_ms / sframes); g.wait_ms = 0; }
            stat_t = t; sframes = 0; rsum = rmax = 0; tri_sum = stri_sum = 0;
        }
        double elapsed = o.headless ? frame * DT : t - start;
        if (o.seconds > 0 && elapsed >= o.seconds) break;
    }
    double wall = now_s() - start;
    printf("understorey: %ld frames in %.1f s (%.1f fps)\n", frame, wall, frame / wall);
    if (raw) fclose(raw);
#ifdef UNDERSTOREY_SOUND
    mgs_audio_close();
    if (g_wav) { wav_hdr(g_wav, g_wavn); fclose(g_wav); printf("understorey: wrote %.1f s of audio\n", g_wavn / (double)MGS_SR); }
#endif
    if (!o.headless) mgs_input_close(&in);
    mgs_gl_flipstats(); mgs_gl_close(&g);
    return 0;
}
