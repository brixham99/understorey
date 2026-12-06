/* Understorey - Modern Game Studio experiment #3.
 *
 * A kiwi foraging through thick native New Zealand forest: ancient trunks and
 * young saplings, a dense understorey of tree ferns and ground ferns (no grass),
 * rolling hills, and shafts of sun creeping through gaps in the canopy.
 *
 * Goal: sniff out the hidden patches of kai (insects, grubs, worms) in the leaf
 * litter and probe them with your beak before dusk falls.
 *
 * Everything is procedural: terrain, trees, ferns, the kiwi, the light.
 */
#include "loop.h"
#include "noise.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N        320                  /* heightmap cells across */
#define CELL     1.25f
#define EXT      (N * CELL * 0.5f)
#define NG       (N + 1)
#define CHUNK    16
#define NCH      (N / CHUNK)
#define FAR      95.0f                /* forest visibility */
#define FOV      (66.0f * MGS_PI / 180.0f)

#define NTREE    900
#define NFERN    16000
#define NFOOD    6
#define NMOTES   1400
#define NMIST    260
#define NSPARK   256

enum { TR_ANCIENT, TR_MATURE, TR_YOUNG, TR_NIKAU };
enum { FN_GROUND, FN_TREE };

typedef struct {
    float x, z, y;          /* base */
    float h, r;             /* trunk height, radius */
    float lean_x, lean_z;
    float canopy_r, canopy_h;
    int kind;
    uint32_t seed;
} tree;

typedef struct {
    float x, z, y;
    float size, rot;
    int kind;
    uint32_t seed;
} fern;

typedef struct { vec3 p; int found; float hint; } food;
typedef struct { vec3 p, v; float life, seed; } spark;
typedef struct { float x, y, z, seed; } mote;

static float HGT[NG * NG];
static float LGT[NG * NG];            /* dappled sunlight on the floor 0..1 */
static float MOSS[NG * NG];
static float CHMIN[NCH * NCH], CHMAX[NCH * NCH];

static tree TREES[NTREE]; static int ntree;
static fern FERNS[NFERN]; static int nfern;

static struct {
    uint32_t seed, rng;
    float t, dusk;                    /* dusk 0 (afternoon) .. 1 (dark) */
    int nohud, autopilot, state;      /* state 0 play, 1 done */
    /* kiwi */
    vec3 pos; float yaw, speed, step, probe, sniff;
    /* camera */
    float cam_yaw, orbit;
    vec3 cam, look;
    mat4 proj;
    int w, h;
    food fd[NFOOD]; int nfound;
    float done_t;
    mote motes[NMOTES], mist[NMIST];
    spark sp[NSPARK]; int nsp;
    vec3 sun;                         /* direction toward the sun */
    float last_px, last_pz, stuck_t, sidestep, side_dir;
} G;

/* ---------------- terrain ---------------- */

static inline float g_at(const float *a, int i, int j) {
    i = i < 0 ? 0 : i > N ? N : i;
    j = j < 0 ? 0 : j > N ? N : j;
    return a[j * NG + i];
}
static float bil(const float *a, float x, float z) {
    float fx = (x + EXT) / CELL, fz = (z + EXT) / CELL;
    int i = (int)floorf(fx), j = (int)floorf(fz);
    float tx = fx - i, tz = fz - j;
    return lerpf(lerpf(g_at(a, i, j), g_at(a, i + 1, j), tx), lerpf(g_at(a, i, j + 1), g_at(a, i + 1, j + 1), tx), tz);
}
static float gh(float x, float z) { return bil(HGT, x, z); }

static void gen_terrain(uint32_t seed) {
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) {
            float u = i * (4.0f / N), v = j * (4.0f / N);
            int k = j * NG + i;
            float e = mgs_fbm2(u, v, 5, 4, seed);
            float ridge = 1.0f - fabsf(mgs_fbm2(u * 1.5f + 3, v * 1.5f, 4, 6, seed + 17) * 2 - 1);
            float h = (e - 0.5f) * 34.0f + ridge * ridge * 10.0f;
            h += 0.35f * (mgs_fbm2(u * 12, v * 12, 3, 48, seed + 29) - 0.5f);   /* roots & litter bumps */
            HGT[k] = h;
            MOSS[k] = mgs_fbm2(u * 6 + 5, v * 6 + 2, 3, 24, seed + 37);
        }
}

/* is the straight line from p toward the sun blocked by a trunk or canopy? */
static float canopy_block(vec3 p) {
    vec3 L = G.sun;
    float occ = 0;
    for (int t = 0; t < ntree; t++) {
        const tree *tr = &TREES[t];
        /* quick reject: horizontal distance to tree vs max reach of the ray */
        float dx = tr->x - p.x, dz = tr->z - p.z;
        float horiz = sqrtf(L.x * L.x + L.z * L.z);
        if (dx * dx + dz * dz > 70 * 70) continue;
        /* project tree onto ray: p + s*L, s>0 */
        float s = (dx * L.x + (tr->y + tr->h * 0.9f - p.y) * L.y + dz * L.z);
        if (s <= 0) continue;
        vec3 q = v3(p.x + L.x * s, p.y + L.y * s, p.z + L.z * s);
        float cx = tr->x + tr->lean_x * (q.y - tr->y), cz = tr->z + tr->lean_z * (q.y - tr->y);
        float ddx = q.x - cx, ddz = q.z - cz;
        float d = sqrtf(ddx * ddx + ddz * ddz);
        float cr = tr->canopy_r;
        float o = 1.0f - smoothstepf(cr * 0.25f, cr, d);
        /* trunk */
        float st = (dx * L.x + (tr->y + tr->h * 0.5f - p.y) * L.y + dz * L.z);
        if (st > 0) {
            vec3 qt = v3(p.x + L.x * st, p.y + L.y * st, p.z + L.z * st);
            if (qt.y > tr->y && qt.y < tr->y + tr->h) {
                float tx = tr->x + tr->lean_x * (qt.y - tr->y), tz = tr->z + tr->lean_z * (qt.y - tr->y);
                float td = sqrtf((qt.x - tx) * (qt.x - tx) + (qt.z - tz) * (qt.z - tz));
                o = fmaxf(o, (1.0f - smoothstepf(tr->r, tr->r * 2.5f, td)) * 0.8f);
            }
        }
        occ = 1.0f - (1.0f - occ) * (1.0f - o);
        (void)horiz;
    }
    return occ;
}

static void place_trees(uint32_t seed) {
    uint32_t r = seed ^ 0x7EE5u;
    ntree = 0;
    /* jittered grid for even-but-natural spacing */
    const int G_ = 34;
    float span = 2 * EXT - 10;
    for (int j = 0; j < G_ && ntree < NTREE; j++)
        for (int i = 0; i < G_ && ntree < NTREE; i++) {
            if (mgs_randf(&r) < 0.18f) continue;
            tree t;
            t.x = -EXT + 5 + (i + mgs_randf(&r)) * span / G_;
            t.z = -EXT + 5 + (j + mgs_randf(&r)) * span / G_;
            t.y = gh(t.x, t.z) - 0.3f;
            float k = mgs_randf(&r);
            if (k < 0.10f) t.kind = TR_ANCIENT;
            else if (k < 0.45f) t.kind = TR_MATURE;
            else if (k < 0.88f) t.kind = TR_YOUNG;
            else t.kind = TR_NIKAU;
            switch (t.kind) {
            case TR_ANCIENT: t.h = mgs_randr(&r, 30, 40); t.r = mgs_randr(&r, 1.1f, 1.7f); t.canopy_r = mgs_randr(&r, 11, 15); break;
            case TR_MATURE:  t.h = mgs_randr(&r, 18, 27); t.r = mgs_randr(&r, 0.45f, 0.75f); t.canopy_r = mgs_randr(&r, 6, 9); break;
            case TR_YOUNG:   t.h = mgs_randr(&r, 6, 13);  t.r = mgs_randr(&r, 0.12f, 0.25f); t.canopy_r = mgs_randr(&r, 2.2f, 3.8f); break;
            default:         t.h = mgs_randr(&r, 7, 12);  t.r = mgs_randr(&r, 0.18f, 0.26f); t.canopy_r = 3.0f; break;
            }
            t.canopy_h = t.canopy_r * 0.55f;
            t.lean_x = mgs_randr(&r, -0.03f, 0.03f); t.lean_z = mgs_randr(&r, -0.03f, 0.03f);
            t.seed = mgs_rand(&r);
            TREES[ntree++] = t;
        }
}

static void place_ferns(uint32_t seed) {
    uint32_t r = seed ^ 0xFE12u;
    nfern = 0;
    const int G_ = 140;
    float span = 2 * EXT - 6;
    for (int j = 0; j < G_ && nfern < NFERN; j++)
        for (int i = 0; i < G_ && nfern < NFERN; i++) {
            float x = -EXT + 3 + (i + mgs_randf(&r)) * span / G_;
            float z = -EXT + 3 + (j + mgs_randf(&r)) * span / G_;
            float dens = mgs_fbm2(x * 0.02f + 3, z * 0.02f, 3, 64, seed + 5);
            if (mgs_randf(&r) > 0.75f + dens * 0.6f) continue;
            /* keep off trunks */
            int blocked = 0;
            for (int t = 0; t < ntree && !blocked; t++) {
                float dx = TREES[t].x - x, dz = TREES[t].z - z;
                if (dx * dx + dz * dz < (TREES[t].r + 0.6f) * (TREES[t].r + 0.6f)) blocked = 1;
            }
            if (blocked) continue;
            fern f;
            f.x = x; f.z = z; f.y = gh(x, z);
            f.kind = mgs_randf(&r) < 0.12f ? FN_TREE : FN_GROUND;
            f.size = f.kind == FN_TREE ? mgs_randr(&r, 2.2f, 4.0f) : mgs_randr(&r, 1.0f, 2.3f);
            f.rot = mgs_randf(&r) * 2 * MGS_PI;
            f.seed = mgs_rand(&r);
            FERNS[nfern++] = f;
        }
}

static void bake_light(void) {
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) {
            float x = -EXT + i * CELL, z = -EXT + j * CELL;
            vec3 p = v3(x, HGT[j * NG + i] + 0.2f, z);
            float occ = canopy_block(p);
            /* canopy gaps: low-frequency noise opens holes in the canopy so sun shafts reach the floor */
            float n1 = mgs_fbm2(x * 0.045f + 11, z * 0.045f + 7, 3, 40, 1234);
            float n2 = mgs_fbm2(x * 0.16f + 3, z * 0.16f + 9, 2, 40, 4321);       /* smaller dapples */
            float gap = smoothstepf(0.40f, 0.62f, n1) * 0.75f + smoothstepf(0.52f, 0.66f, n2) * 0.45f;
            float tr = 0.16f + 0.84f * clampf(gap, 0, 1);     /* fraction of sunlight passing the canopy */
            LGT[j * NG + i] = 1.0f - (1.0f - tr) * occ;
        }
}

/* ---------------- lighting ---------------- */

static vec3 sun_col(void) { return v3_scale(v3(1.25f, 1.08f, 0.72f), 1.0f - 0.75f * G.dusk); }
static vec3 amb_col(void) { return v3_lerp(v3(0.46f, 0.48f, 0.38f), v3(0.10f, 0.12f, 0.18f), G.dusk); }

static inline vec3 lit(vec3 alb, vec3 n, float sunlit) {
    float s = fmaxf(0, v3_dot(n, G.sun)) * sunlit;
    float sky = 0.55f + 0.45f * n.y;
    vec3 a = amb_col();
    /* bounce light from the leaf litter: keeps undersides from going black */
    vec3 bounce = v3(0.30f, 0.24f, 0.16f);
    vec3 l = v3_add(v3_add(v3_scale(a, sky), v3_scale(sun_col(), s)), bounce);
    return v3_mul(alb, l);
}

/* ---------------- low-level shape helpers ---------------- */

static void tri_n(mgs_rt *rt, vec3 a, vec3 b, vec3 c, vec3 alb, float sunlit, int cull) {
    vec3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
    if (n.y < 0) n = v3_scale(n, -1);
    mgs_tri_flat(rt, a, b, c, lit(alb, n, sunlit), cull);
}

/* tapered tube from a to b */
static void tube(mgs_rt *rt, vec3 a, vec3 b, float ra, float rb, int sides, vec3 alb, float sunlit) {
    vec3 d = v3_norm(v3_sub(b, a));
    vec3 up = fabsf(d.y) > 0.95f ? v3(1, 0, 0) : v3(0, 1, 0);
    vec3 u = v3_norm(v3_cross(d, up)), v = v3_cross(d, u);
    for (int i = 0; i < sides; i++) {
        float a0 = i * 2 * MGS_PI / sides, a1 = (i + 1) * 2 * MGS_PI / sides;
        vec3 r0 = v3_add(v3_scale(u, cosf(a0)), v3_scale(v, sinf(a0)));
        vec3 r1 = v3_add(v3_scale(u, cosf(a1)), v3_scale(v, sinf(a1)));
        vec3 p0 = v3_add(a, v3_scale(r0, ra)), p1 = v3_add(a, v3_scale(r1, ra));
        vec3 p2 = v3_add(b, v3_scale(r0, rb)), p3 = v3_add(b, v3_scale(r1, rb));
        vec3 n0 = r0, n1 = r1;
        mgs_tri(rt, p0, p2, p1, lit(alb, n0, sunlit), lit(alb, n0, sunlit), lit(alb, n1, sunlit), 0);
        mgs_tri(rt, p1, p2, p3, lit(alb, n1, sunlit), lit(alb, n0, sunlit), lit(alb, n1, sunlit), 0);
    }
}

/* flat leaf/frond blade: base at a, tip at b, width w, slight droop */
static void blade(mgs_rt *rt, vec3 a, vec3 b, float w, vec3 alb, float sunlit) {
    vec3 d = v3_sub(b, a);
    vec3 side = v3_norm(v3_cross(d, v3(0, 1, 0)));
    vec3 m1 = v3_add(v3_lerp(a, b, 0.38f), v3_scale(side, w));
    vec3 m2 = v3_add(v3_lerp(a, b, 0.38f), v3_scale(side, -w));
    m1.y -= w * 0.25f; m2.y -= w * 0.25f;
    vec3 c1 = alb, c2 = v3_scale(alb, 0.8f);
    tri_n(rt, a, m1, b, c1, sunlit, 0);
    tri_n(rt, a, b, m2, c2, sunlit, 0);
}

/* ---------------- trees ---------------- */

/* a lumpy foliage mass: icosphere-ish from an octahedron, subdivided once, with
 * per-vertex jitter; undersides darker. */
static void draw_canopy_blob(mgs_rt *rt, vec3 c, float rx, float ry, uint32_t seed, vec3 alb, float sunlit) {
    enum { LA = 10, LB = 6 };
    vec3 ring[LB][LA];
    for (int j = 0; j < LB; j++) {
        float phi = -MGS_PI / 2 + (j + 1) * MGS_PI / (LB + 1);
        for (int i = 0; i < LA; i++) {
            float th = i * 2 * MGS_PI / LA + j * 0.31f;
            float k = 0.78f + 0.40f * mgs_hashf(i + j * 13, (int)(seed & 1023), seed);
            ring[j][i] = v3(c.x + cosf(phi) * cosf(th) * rx * k, c.y + sinf(phi) * ry * k, c.z + cosf(phi) * sinf(th) * rx * k);
        }
    }
    vec3 top = v3(c.x, c.y + ry * (0.9f + 0.2f * mgs_hashf(3, 4, seed)), c.z), bot = v3(c.x, c.y - ry * 0.7f, c.z);
    for (int j = 0; j + 1 < LB; j++)
        for (int i = 0; i < LA; i++) {
            int k = (i + 1) % LA;
            float up = (float)j / (LB - 1);
            vec3 col = v3_scale(alb, 0.7f + 0.55f * up);
            col = v3_scale(col, 0.85f + 0.3f * mgs_hashf(i, j, seed));
            tri_n(rt, ring[j][i], ring[j][k], ring[j + 1][i], col, sunlit * (0.6f + 0.4f * up), 0);
            tri_n(rt, ring[j][k], ring[j + 1][k], ring[j + 1][i], v3_scale(col, 0.92f), sunlit * (0.6f + 0.4f * up), 0);
        }
    for (int i = 0; i < LA; i++) {
        int k = (i + 1) % LA;
        tri_n(rt, top, ring[LB - 1][i], ring[LB - 1][k], v3_scale(alb, 1.25f), fminf(1, sunlit + 0.3f), 0);
        tri_n(rt, bot, ring[0][k], ring[0][i], v3_scale(alb, 0.45f), sunlit * 0.35f, 0);
    }
}

static void draw_tree(mgs_rt *rt, const tree *t, float dist) {
    uint32_t s = t->seed;
    float sunlit = bil(LGT, t->x, t->z) * 0.5f + 0.3f;
    vec3 base = v3(t->x, t->y, t->z);
    vec3 top = v3(t->x + t->lean_x * t->h, t->y + t->h, t->z + t->lean_z * t->h);
    if (t->kind == TR_NIKAU) {
        tube(rt, base, top, t->r * 1.2f, t->r, 6, v3(120, 128, 96), sunlit);
        /* crown of arching fronds */
        int nf = 9;
        for (int i = 0; i < nf; i++) {
            float a = i * 2 * MGS_PI / nf + (s & 15) * 0.1f;
            float L = t->canopy_r * (0.9f + 0.3f * mgs_hashf(i, 1, s));
            vec3 mid = v3(top.x + cosf(a) * L * 0.55f, top.y + L * 0.35f, top.z + sinf(a) * L * 0.55f);
            vec3 tip = v3(top.x + cosf(a) * L, top.y - L * 0.15f, top.z + sinf(a) * L);
            vec3 col = v3(60, 110, 48);
            blade(rt, top, mid, 0.45f, col, sunlit);
            blade(rt, mid, tip, 0.35f, col, sunlit);
        }
        return;
    }
    vec3 bark;
    switch (t->kind) {
    case TR_ANCIENT: bark = v3(78, 62, 50); break;
    case TR_MATURE:  bark = v3(88, 74, 60); break;
    default:         bark = v3(104, 92, 72); break;
    }
    float mossy = mgs_hashf((int)(s & 255), 3, s);
    bark = v3_lerp(bark, v3(70, 96, 52), mossy * 0.45f);
    int sides = dist > 40 ? 5 : (t->kind == TR_ANCIENT ? 9 : 6);
    /* trunk in two segments with a slight bend */
    vec3 mid = v3_lerp(base, top, 0.5f);
    mid.x += (mgs_hashf(1, 2, s) - 0.5f) * t->r * 1.5f;
    tube(rt, base, mid, t->r * 1.15f, t->r * 0.9f, sides, bark, sunlit * 0.8f);
    tube(rt, mid, top, t->r * 0.9f, t->r * 0.6f, sides, bark, sunlit * 0.9f);
    if (t->kind == TR_ANCIENT && dist < 60) {
        /* buttress roots */
        for (int i = 0; i < 5; i++) {
            float a = i * 2 * MGS_PI / 5 + (s & 7);
            vec3 r0 = v3(t->x + cosf(a) * t->r * 0.6f, t->y + 3.2f, t->z + sinf(a) * t->r * 0.6f);
            vec3 r1 = v3(t->x + cosf(a) * t->r * 3.0f, gh(t->x + cosf(a) * t->r * 3.0f, t->z + sinf(a) * t->r * 3.0f) - 0.1f, t->z + sinf(a) * t->r * 3.0f);
            vec3 side = v3(-sinf(a) * t->r * 0.35f, 0, cosf(a) * t->r * 0.35f);
            tri_n(rt, v3_add(r0, side), v3_sub(r0, side), r1, bark, sunlit * 0.7f, 0);
        }
    }
    /* canopy */
    vec3 leaf;
    float lv = mgs_hashf(5, 6, s);
    if (t->kind == TR_ANCIENT) leaf = v3_lerp(v3(34, 62, 30), v3(48, 76, 34), lv);
    else if (t->kind == TR_MATURE) leaf = v3_lerp(v3(40, 74, 34), v3(62, 96, 40), lv);
    else leaf = v3_lerp(v3(70, 112, 46), v3(96, 136, 56), lv);
    int nb = t->kind == TR_ANCIENT ? 5 : t->kind == TR_MATURE ? 3 : 2;
    if (dist > 60) nb = nb > 2 ? 2 : nb;
    for (int b = 0; b < nb; b++) {
        float a = b * 2 * MGS_PI / nb + (s & 31) * 0.2f;
        float rr = b == 0 ? 0 : t->canopy_r * 0.5f;
        vec3 c = v3(top.x + cosf(a) * rr, top.y + t->canopy_h * (b == 0 ? 0.25f : -0.1f) + (mgs_hashf(b, 9, s) - 0.5f) * 2.0f,
                    top.z + sinf(a) * rr);
        float rx = t->canopy_r * (b == 0 ? 0.85f : 0.6f);
        draw_canopy_blob(rt, c, rx, t->canopy_h * (b == 0 ? 1.0f : 0.75f), s + b * 17, leaf, sunlit + 0.15f);
    }
}

/* ---------------- ferns ---------------- */

/* double-sided quad */
static void quad(mgs_rt *rt, vec3 a, vec3 b, vec3 c, vec3 d, vec3 col, float sunlit) {
    tri_n(rt, a, b, c, col, sunlit, 0);
    tri_n(rt, a, c, d, col, sunlit, 0);
}

/* a fern frond. A curved rachis from `base` heading `ang`, rising then arching
 * over; along it, many paired pinnae (leaflets) angled forward, each a little
 * diamond. Gives the feathery look of NZ crown ferns / silver ferns. */
static void frond(mgs_rt *rt, vec3 base, float ang, float L, float rise, float droop, float pw,
                  vec3 col, float sunlit, int npin, float sway) {
    enum { SEG = 6 };
    vec3 pts[SEG + 1];
    float ca = cosf(ang), sa = sinf(ang);
    for (int i = 0; i <= SEG; i++) {
        float u = (float)i / SEG;
        pts[i] = v3(base.x + ca * L * u + sway * u * u, base.y + L * (rise * u - droop * u * u), base.z + sa * L * u);
    }
    vec3 sd = v3(-sa, 0, ca), fw = v3(ca, 0, sa);
    /* rachis: thin strip */
    for (int i = 0; i < SEG; i++) {
        float w = 0.012f * L + 0.004f;
        quad(rt, v3_add(pts[i], v3_scale(sd, w)), v3_add(pts[i + 1], v3_scale(sd, w)),
             v3_sub(pts[i + 1], v3_scale(sd, w)), v3_sub(pts[i], v3_scale(sd, w)), v3_scale(col, 0.8f), sunlit);
    }
    for (int k = 0; k < npin; k++) {
        float u = ((float)k + 0.6f) / (npin + 0.3f);
        float fi = u * SEG;
        int i0 = (int)fi; if (i0 >= SEG) i0 = SEG - 1;
        vec3 p = v3_lerp(pts[i0], pts[i0 + 1], fi - i0);
        /* leaflet length profile: short at base, widest ~40%, tapering to tip */
        float prof = sinf(MGS_PI * u * (1.45f - 0.45f * u));   /* ~u^0.55 shaped, cheap */
        float pl = pw * prof;
        if (pl < 0.02f) continue;
        float step = L / npin;             /* spacing along rachis */
        float hw = fminf(step * 0.55f, pl * 0.32f);   /* leaflet half-width */
        for (int s = -1; s <= 1; s += 2) {
            vec3 side = v3_scale(sd, (float)s);
            /* leaflet: from rachis, angled forward ~35 degrees, drooping a bit */
            vec3 dir = v3_add(v3_scale(side, 0.82f), v3_scale(fw, 0.57f));
            vec3 tip = v3_add(p, v3_add(v3_scale(dir, pl), v3(0, -pl * 0.22f, 0)));
            vec3 m = v3_lerp(p, tip, 0.5f);
            vec3 w1 = v3_add(m, v3_scale(fw, hw)), w2 = v3_sub(m, v3_scale(fw, hw));
            vec3 c = v3_scale(col, 0.88f + 0.24f * mgs_hashf(k, s + 2, (uint32_t)(L * 1000)));
            tri_n(rt, p, w1, tip, c, sunlit, 0);
            tri_n(rt, p, tip, w2, v3_scale(c, 0.9f), sunlit, 0);
        }
    }
}

static void draw_fern(mgs_rt *rt, const fern *f, float dist) {
    float sunlit = fminf(1.0f, bil(LGT, f->x, f->z) * 0.7f + 0.35f);
    uint32_t s = f->seed;
    float sway = sinf(G.t * 1.1f + (s & 255) * 0.05f) * 0.05f;
    vec3 base = v3(f->x, f->y, f->z);
    int lod = dist > 7 ? (dist > 18 ? 2 : 1) : 0;
    if (f->kind == FN_TREE) {
        /* tree fern (mamaku/ponga): fibrous dark trunk, crown of arching fronds */
        float th = f->size * 0.8f;
        vec3 top = v3(f->x, f->y + th, f->z);
        tube(rt, base, top, 0.11f + 0.05f * f->size, 0.10f + 0.03f * f->size, 6, v3(58, 42, 30), sunlit * 0.6f + 0.1f);
        int nf = lod == 0 ? 9 : lod == 1 ? 7 : 5;
        for (int i = 0; i < nf; i++) {
            float a = f->rot + i * 2 * MGS_PI / nf + mgs_hashf(i, 4, s) * 0.3f;
            float L = f->size * (0.8f + 0.3f * mgs_hashf(i, 4, s));
            vec3 col = v3_lerp(v3(36, 80, 32), v3(64, 110, 42), mgs_hashf(i, 8, s));
            /* some fronds arch up, some spread out flat */
            float rise = 0.25f + 0.35f * mgs_hashf(i, 9, s);
            frond(rt, top, a, L, rise, 0.6f, L * 0.2f, col, sunlit, lod == 0 ? 10 : lod == 1 ? 6 : 3, sway);
        }
        /* dead hanging skirt under the crown (ponga) */
        if (!lod) {
            for (int i = 0; i < 5; i++) {
                float a = f->rot + i * 2 * MGS_PI / 5 + 0.3f;
                vec3 b0 = v3(top.x + cosf(a) * 0.15f, top.y - 0.05f, top.z + sinf(a) * 0.15f);
                vec3 b1 = v3(top.x + cosf(a) * 0.45f, top.y - f->size * 0.45f, top.z + sinf(a) * 0.45f);
                tube(rt, b0, b1, 0.05f, 0.02f, 3, v3(92, 66, 40), sunlit * 0.5f);
            }
        }
        return;
    }
    /* ground fern: rosette of arching, feathery fronds */
    int nf = lod == 0 ? 7 : lod == 1 ? 5 : 3;
    for (int i = 0; i < nf; i++) {
        float a = f->rot + i * 2 * MGS_PI / nf + mgs_hashf(i, 2, s) * 0.5f;
        float L = f->size * (0.8f + 0.4f * mgs_hashf(i, 3, s));
        vec3 col = v3_lerp(v3(40, 86, 34), v3(80, 126, 46), mgs_hashf(i, 6, s));
        frond(rt, base, a, L, 0.7f, 0.45f, L * 0.28f, col, sunlit, lod == 0 ? 8 : lod == 1 ? 4 : 2, sway * 3);
    }
}

/* ---------------- terrain & background ---------------- */

static vec3 vnorm_grid(int i, int j) {
    float hx = g_at(HGT, i + 1, j) - g_at(HGT, i - 1, j);
    float hz = g_at(HGT, i, j + 1) - g_at(HGT, i, j - 1);
    return v3_norm(v3(-hx, 2 * CELL, -hz));
}

static vec3 floor_albedo(int i, int j, int k) {
    float litter = mgs_hashf(i, j, 11);
    vec3 leaf = v3_lerp(v3(92, 64, 38), v3(122, 88, 48), litter);        /* leaf litter */
    vec3 dark = v3(58, 42, 28);
    vec3 c = v3_lerp(dark, leaf, 0.35f + 0.65f * mgs_hashf(i * 3, j * 5, 12));
    float moss = smoothstepf(0.5f, 0.72f, MOSS[k]);
    c = v3_lerp(c, v3(58, 86, 40), moss * 0.6f);
    /* scattered fallen leaves */
    if (mgs_hashf(i, j, 13) > 0.93f) c = v3_lerp(c, v3(150, 104, 46), 0.5f);
    return c;
}

static void draw_terrain(mgs_rt *rt) {
    plane fr[6];
    m4_frustum(&rt->vp, fr);
    int ccx = (int)floorf((G.cam.x + EXT) / CELL), ccz = (int)floorf((G.cam.z + EXT) / CELL);
    int R = (int)(FAR / CELL) + CHUNK;
    for (int kz = (ccz - R) / CHUNK - 1; kz <= (ccz + R) / CHUNK + 1; kz++)
        for (int kx = (ccx - R) / CHUNK - 1; kx <= (ccx + R) / CHUNK + 1; kx++) {
            if (kx < 0 || kz < 0 || kx >= NCH || kz >= NCH) continue;
            int ci = kz * NCH + kx;
            float x0 = -EXT + kx * CHUNK * CELL, z0 = -EXT + kz * CHUNK * CELL;
            float hs = CHUNK * CELL * 0.71f, y0 = CHMIN[ci], y1 = CHMAX[ci];
            vec3 ctr = v3(x0 + CHUNK * CELL * 0.5f, (y0 + y1) * 0.5f, z0 + CHUNK * CELL * 0.5f);
            float dx = ctr.x - G.cam.x, dz = ctr.z - G.cam.z, hy = (y1 - y0) * 0.5f;
            if (dx * dx + dz * dz > (FAR + hs) * (FAR + hs)) continue;
            if (!sphere_in_frustum(fr, ctr, sqrtf(hs * hs + hy * hy))) continue;
            for (int j = kz * CHUNK; j < kz * CHUNK + CHUNK; j++)
                for (int i = kx * CHUNK; i < kx * CHUNK + CHUNK; i++) {
                    float gx0 = -EXT + i * CELL, gz0 = -EXT + j * CELL, gx1 = gx0 + CELL, gz1 = gz0 + CELL;
                    int k00 = j * NG + i, k01 = (j + 1) * NG + i, k10 = j * NG + i + 1, k11 = (j + 1) * NG + i + 1;
                    vec3 a = v3(gx0, HGT[k00], gz0), b = v3(gx0, HGT[k01], gz1), c = v3(gx1, HGT[k10], gz0), d = v3(gx1, HGT[k11], gz1);
                    vec3 na = vnorm_grid(i, j), nb = vnorm_grid(i, j + 1), nc = vnorm_grid(i + 1, j), nd = vnorm_grid(i + 1, j + 1);
                    vec3 ca = lit(floor_albedo(i, j, k00), na, LGT[k00]);
                    vec3 cb = lit(floor_albedo(i, j + 1, k01), nb, LGT[k01]);
                    vec3 cc = lit(floor_albedo(i + 1, j, k10), nc, LGT[k10]);
                    vec3 cd = lit(floor_albedo(i + 1, j + 1, k11), nd, LGT[k11]);
                    mgs_tri(rt, a, b, c, ca, cb, cc, 1);
                    mgs_tri(rt, c, b, d, cc, cb, cd, 1);
                }
        }
}

/* the canopy ceiling / gloom: vertical gradient from dark green below to pale light above */
static void draw_gloom(mgs_rt *rt, const mat4 *view) {
    const float *m = view->m;
    vec3 r = v3(m[0], m[4], m[8]), u = v3(m[1], m[5], m[9]), f = v3(-m[2], -m[6], -m[10]);
    float ty = tanf(FOV * 0.5f), tx = ty * rt->w / rt->h;
    vec3 dx = v3_scale(r, 2.0f * tx / rt->w);
    vec3 sunh = v3_norm(v3(G.sun.x, 0, G.sun.z));
    float dk = 1.0f - 0.8f * G.dusk;
    for (int y = 0; y < rt->h; y++) {
        float ny = (1.0f - 2.0f * (y + 0.5f) / rt->h) * ty;
        vec3 d = v3_add(v3_add(f, v3_scale(u, ny)), v3_scale(r, (1.0f / rt->w - 1.0f) * tx));
        uint32_t *row = rt->color + (size_t)y * rt->w;
        float *drow = rt->depth + (size_t)y * rt->w;
        for (int x = 0; x < rt->w; x++, d = v3_add(d, dx)) {
            if (drow[x] != 0.0f) continue;
            vec3 dn = v3_norm(d);
            float e = dn.y;
            vec3 low = v3(34, 44, 32), mid = v3(52, 72, 44), hi = v3(120, 150, 90);
            vec3 c = e < 0.25f ? v3_lerp(low, mid, clampf((e + 0.3f) / 0.55f, 0, 1)) : v3_lerp(mid, hi, clampf((e - 0.25f) / 0.6f, 0, 1));
            float hz = fmaxf(0, dn.x * sunh.x + dn.z * sunh.z);
            float glow = powf(hz, 4.0f) * expf(-fabsf(e - 0.15f) * 3.0f);
            c = v3_lerp(c, v3(236, 214, 140), glow * 0.55f);
            c = v3_scale(c, dk);
            row[x] = mgs_rgb(c.x, c.y, c.z);
        }
    }
}

/* ---------------- the kiwi ---------------- */

typedef struct { vec3 p; float yaw, size, step, speed, probe; } kpose;
static kpose KQ; static float KC, KS, KCP, KSP;

/* local: +z forward (beak), y up. probe pitches the body forward. */
static vec3 KP(float lx, float ly, float lz) {
    float bob = fabsf(sinf(KQ.step)) * 0.025f * clampf(KQ.speed / 2.0f, 0, 1);
    vec3 l = v3(lx, ly + bob - 0.12f * KQ.probe, lz + 0.05f * KQ.probe);
    float y = l.y * KCP - l.z * KSP, z = l.y * KSP + l.z * KCP;
    return v3_add(KQ.p, v3_scale(v3(l.x * KC + z * KS, y, -l.x * KS + z * KC), KQ.size));
}

static void draw_kiwi(mgs_rt *rt, const kpose *q) {
    KQ = *q;
    KC = cosf(q->yaw); KS = sinf(q->yaw);
    float pr = fmaxf(0, q->probe);
    float pitch = pr * 0.55f + 0.10f;               /* kiwi carry their body tipped forward */
    KCP = cosf(pitch); KSP = sinf(pitch);
    float sunlit = fminf(1.0f, bil(LGT, q->p.x, q->p.z) * 0.6f + 0.55f);
    vec3 brown = v3(126, 94, 60), dark = v3(84, 60, 38), beak = v3(222, 200, 160), skin = v3(156, 128, 98);
    /* body: rings stacked along the body axis, from the fat rump (back) to the small head (front).
     * kiwi are pear-shaped: big round rear, tapering to a small head with no neck. */
    enum { NPHI = 9, NTH = 16 };
    /* superellipsoid profile along the body axis: u in [-1,1] tail..head.
     * Big round rump, tapering smoothly to a small head. */
    vec3 grid[NPHI + 1][NTH];
    for (int j = 0; j <= NPHI; j++) {
        float phi = -MGS_PI / 2 + MGS_PI * j / NPHI;          /* -90 tail .. +90 head */
        float u = sinf(phi);
        /* radius profile: fat at the back (u<0), slim toward the head */
        float taper = u > 0 ? powf(cosf(phi), 0.85f) : powf(cosf(phi), 0.55f);
        float zc = 0.50f * u;
        float yc = 0.39f + 0.04f * (1 - u * u) - 0.03f * fmaxf(0, u);
        for (int i = 0; i < NTH; i++) {
            float a2 = i * 2 * MGS_PI / NTH;
            float shag = 1.0f + 0.035f * sinf(a2 * 6 + j * 1.7f) + 0.03f * (mgs_hashf(i, j, 77) - 0.5f);
            float rx = 0.33f * taper * shag, ryy = 0.35f * taper * shag;
            grid[j][i] = KP(sinf(a2) * rx, yc + cosf(a2) * ryy, zc);
        }
    }
    vec3 centre = KP(0, 0.40f, 0);
    for (int j = 0; j < NPHI; j++)
        for (int i = 0; i < NTH; i++) {
            int k = (i + 1) % NTH;
            float v = mgs_hashf(i, j, 78);
            vec3 alb = v3_lerp(dark, brown, 0.35f + 0.65f * v);
            if (((i * 3 + j) % 3) == 0) alb = v3_lerp(alb, v3(156, 122, 80), 0.3f);   /* feather streaks */
            vec3 c = v3_scale(v3_add(v3_add(grid[j][i], grid[j][k]), v3_add(grid[j + 1][i], grid[j + 1][k])), 0.25f);
            vec3 n = v3_norm(v3_cross(v3_sub(grid[j][k], grid[j][i]), v3_sub(grid[j + 1][i], grid[j][i])));
            if (v3_dot(n, v3_sub(c, centre)) < 0) n = v3_scale(n, -1);
            /* soft top light: brighten upward-facing */
            /* kiwi: soft feather shading, lift the dark side so it reads as brown plumage not a black hole */
            vec3 l = lit(alb, n, sunlit * 0.6f + 0.3f);
            vec3 lc = v3_add(l, v3_mul(alb, v3(0.28f, 0.22f, 0.15f)));
        
            mgs_tri_flat(rt, grid[j][i], grid[j][k], grid[j + 1][i], lc, 0);
            mgs_tri_flat(rt, grid[j][k], grid[j + 1][k], grid[j + 1][i], lc, 0);
        }
    /* long slender ivory beak from the head, slightly down-curved */
    vec3 b0 = KP(0, 0.38f, 0.44f);
    float ext = 0.66f;
    vec3 bm = KP(0, 0.40f - 0.08f * pr, 0.44f + ext * 0.55f);
    vec3 tip = KP(0, 0.36f - 0.22f * pr, 0.44f + ext);
    tube(rt, b0, bm, 0.035f, 0.024f, 5, beak, sunlit);
    tube(rt, bm, tip, 0.024f, 0.008f, 5, beak, sunlit);
    /* legs: stout, set back under the body */
    for (int sd = -1; sd <= 1; sd += 2) {
        float ph = q->step + (sd > 0 ? 0 : MGS_PI);
        float sw = sinf(ph) * 0.12f * clampf(q->speed / 2.0f, 0, 1);
        float lift = fmaxf(0, cosf(ph)) * 0.06f * clampf(q->speed / 2.0f, 0, 1);
        vec3 hip = KP(sd * 0.13f, 0.22f, -0.12f);
        vec3 foot = KP(sd * 0.14f, 0.0f + lift, -0.08f + sw);
        tube(rt, hip, foot, 0.05f, 0.04f, 5, skin, sunlit * 0.8f);
        vec3 toe = KP(sd * 0.14f, 0.0f + lift, 0.08f + sw);
        tube(rt, foot, toe, 0.035f, 0.012f, 3, skin, sunlit * 0.8f);
    }
}

/* ---------------- instancing trees & ferns ---------------- */

static void draw_vegetation(mgs_rt *rt) {
    plane fr[6];
    m4_frustum(&rt->vp, fr);
    for (int t = 0; t < ntree; t++) {
        const tree *tr = &TREES[t];
        float dx = tr->x - G.cam.x, dz = tr->z - G.cam.z;
        float d = sqrtf(dx * dx + dz * dz);
        if (d > FAR + tr->canopy_r + 10) continue;
        vec3 c = v3(tr->x, tr->y + tr->h * 0.6f, tr->z);
        if (!sphere_in_frustum(fr, c, tr->h * 0.7f + tr->canopy_r)) continue;
        draw_tree(rt, tr, d);
    }
    for (int i = 0; i < nfern; i++) {
        const fern *f = &FERNS[i];
        float dx = f->x - G.cam.x, dz = f->z - G.cam.z;
        float d = sqrtf(dx * dx + dz * dz);
        float fd = (FAR * 0.6f + f->size * 3) * (f->kind == FN_TREE ? 1.0f : 0.7f);
        if (d > fd) continue;
        if (!sphere_in_frustum(fr, v3(f->x, f->y + f->size, f->z), f->size * 2.0f + 1.0f)) continue;
        draw_fern(rt, f, d);
    }
}

/* ---------------- god rays ---------------- */

/* shafts of sun creeping through canopy gaps: additive sprite chains that run
 * from the forest floor up toward the sun, strongest where the floor is lit */
/* shafts of sun creeping through canopy gaps: slanted additive quads that run from
 * high in the canopy down to the lit patches of forest floor, strongest where the floor is lit */
static void ray_quad(mgs_rt *rt, vec3 a, vec3 b, vec3 c, vec3 d, vec3 col, float aa, float ab) {
    /* a,b = top edge (alpha aa), c,d = bottom edge (alpha ab) -- emulate gradient with strips */
    enum { ST = 5 };
    for (int k = 0; k < ST; k++) {
        float t0 = (float)k / ST, t1 = (float)(k + 1) / ST;
        vec3 p0 = v3_lerp(a, c, t0), p1 = v3_lerp(b, d, t0);
        vec3 p2 = v3_lerp(b, d, t1), p3 = v3_lerp(a, c, t1);
        float al = lerpf(aa, ab, (t0 + t1) * 0.5f);
        /* draw as two triangles of additive sprites? use mgs_tri with additive? not available: use points along strip */
        int nx = 3;
        for (int q = 0; q < nx; q++) {
            float u = (q + 0.5f) / nx;
            vec3 top = v3_lerp(p0, p1, u), bot = v3_lerp(p3, p2, u);
            vec3 m = v3_lerp(top, bot, 0.5f);
            float w = v3_len(v3_sub(p1, p0)) / nx;
            mgs_point(rt, m, col, w * 1.25f, al, 1, 0);
        }
    }
}

static void draw_godrays(mgs_rt *rt) {
    if (G.dusk > 0.92f) return;
    vec3 L = G.sun;
    float power = (1.0f - G.dusk) * (1.0f - G.dusk);
    int ci0 = (int)floorf((G.cam.x + EXT) / CELL), cj0 = (int)floorf((G.cam.z + EXT) / CELL);
    int R = (int)(FAR * 0.8f / CELL);
    /* horizontal direction perpendicular to the sun's horizontal projection, for shaft width */
    vec3 Lh = v3_norm(v3(L.x, 0, L.z));
    vec3 side = v3(-Lh.z, 0, Lh.x);
    for (int j = cj0 - R; j <= cj0 + R; j += 2)
        for (int i = ci0 - R; i <= ci0 + R; i += 2) {
            if (i < 0 || j < 0 || i > N || j > N) continue;
            float l = LGT[j * NG + i];
            if (l < 0.62f) continue;
            float hv = mgs_hashf(i, j, 91);
            if (hv > 0.30f) continue;                         /* sparse: a few shafts */
            float x = -EXT + i * CELL, z = -EXT + j * CELL;
            float dx = x - G.cam.x, dz = z - G.cam.z;
            float d = sqrtf(dx * dx + dz * dz);
            if (d > FAR * 0.8f || d < 2.0f) continue;
            float yb = HGT[j * NG + i];
            float len = 26.0f;
            float flicker = 0.82f + 0.18f * sinf(G.t * 0.5f + hv * 40.0f);
            float strength = smoothstepf(0.62f, 0.95f, l) * power * flicker;
            float wbot = 1.1f + 1.2f * hv, wtop = wbot * 2.2f;
            vec3 base = v3(x, yb + 0.05f, z);
            vec3 top = v3(x + L.x * len, yb + L.y * len, z + L.z * len);
            vec3 a = v3_add(top, v3_scale(side, wtop)), b = v3_sub(top, v3_scale(side, wtop));
            vec3 c = v3_add(base, v3_scale(side, wbot)), e = v3_sub(base, v3_scale(side, wbot));
            ray_quad(rt, a, b, c, e, v3(255, 228, 160), 0.02f * strength, 0.22f * strength);
        }
}

/* ---------------- atmospheric particles ---------------- */

static void draw_particles(mgs_rt *rt) {
    for (int i = 0; i < NMOTES; i++) {
        const mote *m = &G.motes[i];
        float dx = m->x - G.cam.x, dz = m->z - G.cam.z;
        if (dx * dx + dz * dz > 50 * 50) continue;
        float l = bil(LGT, m->x, m->z);
        float tw = 0.5f + 0.5f * sinf(G.t * 2.0f + m->seed * 40);
        float a = (0.15f + 0.7f * l) * tw * (1.0f - 0.7f * G.dusk);
        mgs_point(rt, v3(m->x, m->y, m->z), v3(255, 236, 180), 0.035f + 0.03f * m->seed, a, 1, 0);
    }
    float mist_a = 0.10f + 0.06f * G.dusk;
    for (int i = 0; i < NMIST; i++) {
        const mote *m = &G.mist[i];
        float dx = m->x - G.cam.x, dz = m->z - G.cam.z;
        if (dx * dx + dz * dz > 60 * 60) continue;
        mgs_point(rt, v3(m->x, m->y, m->z), v3(196, 206, 190), 3.5f + 3.0f * m->seed, mist_a, 0, 0);
    }
    for (int i = 0; i < NSPARK; i++)
        if (G.sp[i].life > 0)
            mgs_point(rt, G.sp[i].p, v3(255, 214, 120), 0.09f, clampf(G.sp[i].life, 0, 1) * 0.9f, 1, 0);
}

static void spark_burst(vec3 at, int n, float speed) {
    for (int i = 0; i < n; i++) {
        spark *s = &G.sp[G.nsp++ % NSPARK];
        vec3 d = v3(mgs_randr(&G.rng, -1, 1), mgs_randr(&G.rng, 0.2f, 1.2f), mgs_randr(&G.rng, -1, 1));
        s->p = at; s->v = v3_scale(d, speed * mgs_randr(&G.rng, 0.4f, 1));
        s->life = mgs_randr(&G.rng, 0.6f, 1.4f); s->seed = mgs_randf(&G.rng);
    }
}

/* ---------------- world setup ---------------- */

static float ang_diff(float a) {
    while (a > MGS_PI) a -= 2 * MGS_PI;
    while (a < -MGS_PI) a += 2 * MGS_PI;
    return a;
}

static int near_trunk(float x, float z, float pad) {
    for (int t = 0; t < ntree; t++) {
        float dx = TREES[t].x - x, dz = TREES[t].z - z, r = TREES[t].r + pad;
        if (dx * dx + dz * dz < r * r) return 1;
    }
    return 0;
}

/* pick a free spot near (cx,cz) at distance in [d0,d1] */
static vec3 free_spot(float cx, float cz, float d0, float d1) {
    for (int tries = 0; tries < 400; tries++) {
        float a = mgs_randf(&G.rng) * 2 * MGS_PI, d = mgs_randr(&G.rng, d0, d1);
        float x = cx + cosf(a) * d, z = cz + sinf(a) * d;
        if (fabsf(x) > EXT - 20 || fabsf(z) > EXT - 20) continue;
        if (near_trunk(x, z, 1.2f)) continue;
        return v3(x, gh(x, z), z);
    }
    return v3(cx + d0, gh(cx + d0, cz), cz);
}

static void place_food(void) {
    /* food patches chain out from the start so each next one is a short sniff away,
     * never too close to an earlier patch */
    vec3 from = G.pos;
    for (int k = 0; k < NFOOD; k++) {
        vec3 best = from; float bestscore = -1;
        for (int tries = 0; tries < 60; tries++) {
            vec3 p = free_spot(from.x, from.z, k == 0 ? 11 : 15, k == 0 ? 17 : 24);
            float nearest = 1e9f;
            float d0 = sqrtf((p.x - G.pos.x) * (p.x - G.pos.x) + (p.z - G.pos.z) * (p.z - G.pos.z));
            nearest = d0;
            for (int j = 0; j < k; j++) {
                float d = sqrtf((p.x - G.fd[j].p.x) * (p.x - G.fd[j].p.x) + (p.z - G.fd[j].p.z) * (p.z - G.fd[j].p.z));
                if (d < nearest) nearest = d;
            }
            if (nearest > bestscore) { bestscore = nearest; best = p; }
            if (nearest > 13.0f) break;
        }
        G.fd[k].p = best; G.fd[k].found = 0; G.fd[k].hint = 0;
        from = best;
    }
    G.nfound = 0;
}

static void init_particles(void) {
    for (int i = 0; i < NMOTES; i++) {
        mote *m = &G.motes[i];
        m->x = G.pos.x + mgs_randr(&G.rng, -45, 45);
        m->z = G.pos.z + mgs_randr(&G.rng, -45, 45);
        m->seed = mgs_randf(&G.rng);
        m->y = gh(m->x, m->z) + 0.3f + m->seed * m->seed * 9.0f;
    }
    for (int i = 0; i < NMIST; i++) {
        mote *m = &G.mist[i];
        m->x = G.pos.x + mgs_randr(&G.rng, -55, 55);
        m->z = G.pos.z + mgs_randr(&G.rng, -55, 55);
        m->seed = mgs_randf(&G.rng);
        m->y = gh(m->x, m->z) + 0.6f + m->seed * 1.2f;
    }
}

static void build_world(void) {
    gen_terrain(G.seed);
    place_trees(G.seed);
    place_ferns(G.seed);
    double t0 = mgs_now();
    bake_light();
    printf("understorey: %d trees, %d ferns, light baked in %.2fs\n", ntree, nfern, mgs_now() - t0);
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
}

static int init(mgs_app *app, int w, int h) {
    (void)app;
    G.w = w; G.h = h;
    G.rng = 0x5EED1234u;
    G.seed = 20261204u;
    if (getenv("UNDERSTOREY_SEED")) G.seed = (uint32_t)strtoul(getenv("UNDERSTOREY_SEED"), 0, 10);
    G.nohud = getenv("UNDERSTOREY_NOHUD") && atoi(getenv("UNDERSTOREY_NOHUD"));
    G.sun = v3_norm(v3(-0.45f, 0.62f, -0.64f));
    build_world();
    G.proj = m4_perspective(FOV, (float)w / h, 0.1f, 600.0f);
    printf("understorey: %dx%d. Left stick move, A probe, right stick look, Back, Guide or Back+Start quits\n", w, h);
    return 0;
}

/* ---------------- game logic ---------------- */

#define DAY_LEN   105.0f     /* seconds from afternoon to nightfall */
#define PROBE_R   2.2f
#define SNIFF_R   26.0f

/* camera offset distance shortened if a trunk sits behind the kiwi */
static float cam_blocked(vec3 from, vec3 to) {
    for (int t = 0; t < ntree; t++) {
        const tree *tr = &TREES[t];
        float dx = to.x - from.x, dz = to.z - from.z;
        float l2 = dx * dx + dz * dz;
        if (l2 < 1e-4f) continue;
        float u = ((tr->x - from.x) * dx + (tr->z - from.z) * dz) / l2;
        if (u < 0.05f || u > 1.0f) continue;
        float px = from.x + dx * u - tr->x, pz = from.z + dz * u - tr->z;
        float r = tr->r + 0.9f + tr->canopy_r * 0.0f;
        if (px * px + pz * pz < r * r) return u;
    }
    return 1.0f;
}

static void update(mgs_app *app, const mgs_input *in, float dt) {
    (void)app;
    G.t += dt;
    float lx = -in->lx, ly = in->ly;     /* camera looks down +Z at yaw 0, so screen-right is -X; invert stick X so left is left */
    G.autopilot = !in->pad_connected && !in->kbd_connected;

    /* dusk creeps in */
    if (G.state == 0) G.dusk = clampf(G.t / DAY_LEN, 0, 1);

    /* camera orbit with right stick (springs back when released) */
    G.orbit += in->rx * 2.2f * dt;
    if (fabsf(in->rx) < 0.05f) G.orbit -= G.orbit * fminf(1, dt * 1.2f);

    /* nearest unfound food patch */
    int best = -1; float bdist = 1e30f;
    for (int k = 0; k < NFOOD; k++) {
        if (G.fd[k].found) continue;
        float dx = G.fd[k].p.x - G.pos.x, dz = G.fd[k].p.z - G.pos.z;
        float d = sqrtf(dx * dx + dz * dz);
        if (d < bdist) { bdist = d; best = k; }
    }

    int probe_btn = (in->pressed & (MGS_A | MGS_X)) != 0;
    if (G.autopilot && G.state == 0 && best >= 0) {
        float want = atan2f(G.fd[best].p.x - G.pos.x, G.fd[best].p.z - G.pos.z);
        float diff = ang_diff(want - G.cam_yaw);
        lx = sinf(diff) * 0.9f; ly = cosf(diff) * 0.9f;
        if (bdist < PROBE_R * 0.8f) {
            probe_btn = 1;
            /* face the patch so the beak lands on it */
            float fy = atan2f(G.fd[best].p.x - G.pos.x, G.fd[best].p.z - G.pos.z);
            G.yaw += ang_diff(fy - G.yaw) * 0.3f;
            if (bdist < 0.9f) { lx = ly = 0; }
        }
        /* steer around trunks: if one is close ahead, veer to the side.
         * Each trunk always pushes to the same side relative to the target direction,
         * so overlapping trunks can't cancel each other into a standstill. */
        float avoid = 0;
        for (int t = 0; t < ntree; t++) {
            float dx = TREES[t].x - G.pos.x, dz = TREES[t].z - G.pos.z;
            float d = sqrtf(dx * dx + dz * dz);
            if (d > 3.5f + TREES[t].r) continue;
            float a = atan2f(dx, dz);
            float rel = ang_diff(a - G.yaw);
            float ahead = cosf(rel);
            if (ahead > 0.2f) {
                float w = (1.0f - d / (3.5f + TREES[t].r)) * ahead;
                float side = rel > 0.05f ? -1.0f : rel < -0.05f ? 1.0f : ((TREES[t].seed & 1) ? 1.0f : -1.0f);
                avoid += side * w * 1.6f;
            }
        }
        if (avoid != 0) {
            /* rotate the steering vector sideways in camera space */
            float a = clampf(avoid, -1.3f, 1.3f);
            float nlx = lx * cosf(a) + ly * sinf(a), nly = -lx * sinf(a) + ly * cosf(a);
            lx = nlx; ly = nly;
        }
        /* stuck detection: if we haven't moved for a while, commit to a sidestep for a bit */
        {
            float moved = sqrtf((G.pos.x - G.last_px) * (G.pos.x - G.last_px) + (G.pos.z - G.last_pz) * (G.pos.z - G.last_pz));
            G.last_px = G.pos.x; G.last_pz = G.pos.z;
            if (moved < 0.004f && bdist > PROBE_R * 0.8f) G.stuck_t += dt; else G.stuck_t = fmaxf(0, G.stuck_t - dt * 2);
            if (G.stuck_t > 0.8f && G.sidestep <= 0) { G.sidestep = 1.6f; G.side_dir = -G.side_dir; G.stuck_t = 0; }
            if (G.sidestep > 0) {
                G.sidestep -= dt;
                float a = 1.35f * G.side_dir;
                float nlx = lx * cosf(a) + ly * sinf(a), nly = -lx * sinf(a) + ly * cosf(a);
                lx = nlx; ly = nly;
            }
        }
    }

    if (G.state == 0) {
        /* movement relative to camera */
        float mag = sqrtf(lx * lx + ly * ly);
        if (mag > 1) { lx /= mag; ly /= mag; mag = 1; }
        float want_speed = 0;
        if (mag > 0.05f && G.probe < 0.3f) {
            float want = G.cam_yaw + atan2f(lx, ly);
            float diff = ang_diff(want - G.yaw);
            G.yaw += diff * fminf(1, dt * 7.0f);
            want_speed = mag * 3.4f;
        }
        G.speed += (want_speed - G.speed) * fminf(1, dt * 6.0f);
        float nx = G.pos.x + sinf(G.yaw) * G.speed * dt, nz = G.pos.z + cosf(G.yaw) * G.speed * dt;
        /* collide with trunks: slide around */
        for (int t = 0; t < ntree; t++) {
            float dx = nx - TREES[t].x, dz = nz - TREES[t].z;
            float r = TREES[t].r + 0.45f;
            float d2 = dx * dx + dz * dz;
            if (d2 < r * r && d2 > 1e-6f) {
                float d = sqrtf(d2);
                nx = TREES[t].x + dx / d * r; nz = TREES[t].z + dz / d * r;
            }
        }
        if (nx < -EXT + 6 || nx > EXT - 6 || nz < -EXT + 6 || nz > EXT - 6) { nx = G.pos.x; nz = G.pos.z; }
        G.pos.x = nx; G.pos.z = nz;
        G.pos.y = gh(nx, nz);
        G.step += dt * 11.0f * clampf(G.speed / 2.5f, 0, 1.5f);

        if (G.speed > 0.5f && fabsf(in->rx) < 0.05f) {
            float d = ang_diff(G.yaw - G.cam_yaw);
            G.cam_yaw += d * fminf(1, dt * 1.2f);
        }

        /* sniffing: when close to a patch the beak twitches and the ground pulses */
        G.sniff += (clampf(1.0f - bdist / SNIFF_R, 0, 1) - G.sniff) * fminf(1, dt * 3);

        /* probe with the beak */
        if (probe_btn && G.probe <= 0) G.probe = 0.001f;
        if (G.probe > 0) {
            G.probe += dt * 2.6f;
            if (G.probe > 1.0f) {     /* beak hits the litter at the bottom of the stroke */
                G.probe = -0.35f;     /* recovery */
                vec3 tip = v3(G.pos.x + sinf(G.yaw) * 0.9f, 0, G.pos.z + cosf(G.yaw) * 0.9f);
                for (int k = 0; k < NFOOD; k++) {
                    if (G.fd[k].found) continue;
                    float dx = G.fd[k].p.x - tip.x, dz = G.fd[k].p.z - tip.z;
                    float dx2 = G.fd[k].p.x - G.pos.x, dz2 = G.fd[k].p.z - G.pos.z;
                    if (dx * dx + dz * dz < PROBE_R * PROBE_R || dx2 * dx2 + dz2 * dz2 < PROBE_R * PROBE_R) {
                        G.fd[k].found = 1; G.nfound++;
                        spark_burst(v3(G.fd[k].p.x, G.fd[k].p.y + 0.3f, G.fd[k].p.z), 22, 2.2f);
                        printf("understorey: kai %d/%d found at t=%.1fs\n", G.nfound, NFOOD, G.t);
                        if (G.nfound == NFOOD) {
                            G.state = 1; G.done_t = 0;
                            printf("understorey: a full belly! the kiwi settles in before dark (%.1fs)\n", G.t);
                        }
                    }
                }
                if (G.nfound < NFOOD) {  /* just litter: a few leaves fly */
                    spark_burst(v3(tip.x, gh(tip.x, tip.z) + 0.2f, tip.z), 4, 1.5f);
                }
            }
        } else if (G.probe < 0) {
            G.probe += dt * 1.2f;
            if (G.probe > 0) G.probe = 0;
        }
    } else {
        G.done_t += dt;
        G.speed *= 0.9f;
        if (((int)(G.done_t * 2)) != ((int)((G.done_t - dt) * 2)) && G.done_t < 6)
            spark_burst(v3(G.pos.x, G.pos.y + 0.6f, G.pos.z), 12, 2.5f);
        if (G.done_t > 8.0f) {
            G.seed = mgs_rand(&G.rng);
            build_world();
            printf("understorey: another afternoon in the bush (seed %u)\n", G.seed);
        }
    }

    /* camera: low, behind the kiwi, under the canopy */
    float cy = G.cam_yaw + G.orbit;
    float dist = 3.3f, height = 1.35f;
    if (G.state == 1) { dist = 5.5f; height = 2.2f; cy += G.done_t * 0.35f; }
    float cyb = cy + 0.5f;          /* camera sits a little off to the side: three-quarter view of the kiwi */
    vec3 look = v3(G.pos.x + sinf(cy) * 3.2f, G.pos.y + 0.5f, G.pos.z + cosf(cy) * 3.2f);
    vec3 want = v3(G.pos.x - sinf(cyb) * dist, 0, G.pos.z - cosf(cyb) * dist);
    /* Keep the camera out of trunks, tree-fern crowns and hills. Instead of yanking the
     * camera onto the kiwi (which filled the screen with its backside), swing it around
     * to the side / raise it a little until the view is clear. */
    float best_score = -1e9f; vec3 best_want = want; float best_h = height;
    for (int ci = 0; ci < 9; ci++) {
        static const float offs[9] = { 0.0f, 0.35f, -0.35f, 0.7f, -0.7f, 1.05f, -1.05f, 1.45f, -1.45f };
        float ang = cyb + offs[ci];
        for (int hi = 0; hi < 2; hi++) {
            float hh = height + hi * 0.9f;
            vec3 w = v3(G.pos.x - sinf(ang) * dist, 0, G.pos.z - cosf(ang) * dist);
            float pen = 0;
            float blk = cam_blocked(G.pos, w);
            if (blk < 1.0f) pen += (1.0f - blk) * 6.0f;
            for (int k = 1; k <= 6; k++) {
                float t = k / 6.0f;
                float sx = look.x + (w.x - look.x) * t, sz = look.z + (w.z - look.z) * t;
                float line_y = look.y + (G.pos.y + hh - look.y) * t;
                float need = gh(sx, sz) + 0.5f;
                if (need > line_y) pen += (need - line_y) * 1.5f;
            }
            w.y = G.pos.y + hh;
            float g = gh(w.x, w.z) + 0.55f;
            if (w.y < g) pen += (g - w.y) * 2.0f;
            for (int i = 0; i < nfern; i++) {
                const fern *f = &FERNS[i];
                if (f->kind != FN_TREE) continue;
                float dx = f->x - w.x, dz = f->z - w.z;
                float rr = 0.5f + f->size * 0.8f;
                if (dx * dx + dz * dz < rr * rr && w.y < f->y + f->size * 1.3f && w.y > f->y - 1.0f) pen += 3.0f;
            }
            /* prefer the default angle and low height; smoothness: prefer staying near current camera */
            float score = -pen - fabsf(offs[ci]) * 0.6f - hi * 0.5f;
            float dcx = w.x - G.cam.x, dcz = w.z - G.cam.z;
            score -= 0.08f * sqrtf(dcx * dcx + dcz * dcz);
            if (score > best_score) { best_score = score; best_want = w; best_h = hh; }
        }
    }
    want = best_want;
    want.y = G.pos.y + best_h;
    {
        float g = gh(want.x, want.z) + 0.55f;
        if (want.y < g) want.y = g;
    }
    G.cam = v3_lerp(G.cam, want, 1.0f - expf(-dt * 5.0f));
    G.look = v3_lerp(G.look, look, 1.0f - expf(-dt * 6.0f));
    if (G.cam.y < gh(G.cam.x, G.cam.z) + 0.5f) G.cam.y = gh(G.cam.x, G.cam.z) + 0.5f;

    /* drifting motes (pollen / insects) and low mist */
    for (int i = 0; i < NMOTES; i++) {
        mote *m = &G.motes[i];
        m->x += (0.25f + 0.3f * sinf(G.t * 0.7f + m->seed * 30)) * dt;
        m->z += (0.15f + 0.3f * cosf(G.t * 0.5f + m->seed * 20)) * dt;
        m->y += sinf(G.t * 1.3f + m->seed * 50) * 0.15f * dt;
        if (m->x > G.cam.x + 45) m->x -= 90; else if (m->x < G.cam.x - 45) m->x += 90;
        if (m->z > G.cam.z + 45) m->z -= 90; else if (m->z < G.cam.z - 45) m->z += 90;
    }
    for (int i = 0; i < NMIST; i++) {
        mote *m = &G.mist[i];
        m->x += 0.35f * dt;
        m->z += 0.12f * dt;
        m->y += (gh(m->x, m->z) + 0.6f + m->seed * 1.2f - m->y) * fminf(1, dt);
        if (m->x > G.cam.x + 55) m->x -= 110; else if (m->x < G.cam.x - 55) m->x += 110;
        if (m->z > G.cam.z + 55) m->z -= 110; else if (m->z < G.cam.z - 55) m->z += 110;
    }
    for (int i = 0; i < NSPARK; i++) {
        spark *s = &G.sp[i];
        if (s->life <= 0) continue;
        s->life -= dt;
        s->v.y -= 4 * dt;
        s->p = v3_add(s->p, v3_scale(s->v, dt));
    }

    if (getenv("UNDERSTOREY_DEBUG") && ((int)(G.t * 60) % 120) == 0)
        printf("t=%.1f dusk=%.2f pos=(%.0f,%.0f) found=%d nearest=%.1f autopilot=%d\n", G.t, G.dusk, G.pos.x, G.pos.z, G.nfound, bdist, G.autopilot);
}

/* ---------------- food patches & render ---------------- */

/* a hidden kai patch: a little mound of disturbed leaf litter with a faint glow
 * that pulses when the kiwi is sniffing nearby */
static void draw_food(mgs_rt *rt) {
    for (int k = 0; k < NFOOD; k++) {
        const food *f = &G.fd[k];
        if (f->found) continue;
        float dx = f->p.x - G.cam.x, dz = f->p.z - G.cam.z;
        float d = sqrtf(dx * dx + dz * dz);
        if (d > 45) continue;
        float dk = sqrtf((f->p.x - G.pos.x) * (f->p.x - G.pos.x) + (f->p.z - G.pos.z) * (f->p.z - G.pos.z));
        float close = 1.0f - smoothstepf(2.0f, SNIFF_R, dk);
        float pulse = 0.5f + 0.5f * sinf(G.t * 3.2f + k);
        /* disturbed litter mound */
        vec3 c = f->p;
        float sunlit = bil(LGT, c.x, c.z);
        vec3 soil = lit(v3(70, 50, 30), v3(0, 1, 0), sunlit);
        vec3 rim = lit(v3(120, 90, 50), v3(0, 1, 0), sunlit);
        enum { MS = 7 };
        vec3 ctr = v3(c.x, c.y + 0.12f, c.z);
        for (int i = 0; i < MS; i++) {
            float a0 = i * 2 * MGS_PI / MS, a1 = (i + 1) * 2 * MGS_PI / MS;
            vec3 p0 = v3(c.x + cosf(a0) * 0.42f, gh(c.x + cosf(a0) * 0.42f, c.z + sinf(a0) * 0.42f) + 0.02f, c.z + sinf(a0) * 0.42f);
            vec3 p1 = v3(c.x + cosf(a1) * 0.42f, gh(c.x + cosf(a1) * 0.42f, c.z + sinf(a1) * 0.42f) + 0.02f, c.z + sinf(a1) * 0.42f);
            mgs_tri_flat(rt, ctr, p0, p1, i & 1 ? soil : rim, 1);
        }
        /* tell-tale shimmer: insects stirring in the litter */
        float a = 0.08f + close * (0.45f + 0.35f * pulse);
        mgs_point(rt, v3(c.x, c.y + 0.25f, c.z), v3(255, 220, 120), 0.55f + 0.25f * pulse * close, a, 1, 0);
        for (int i = 0; i < 3; i++) {
            float ph = G.t * (1.5f + i * 0.4f) + i * 2.1f + k;
            vec3 q = v3(c.x + cosf(ph) * 0.3f, c.y + 0.15f + 0.25f * (0.5f + 0.5f * sinf(ph * 1.7f)), c.z + sinf(ph) * 0.3f);
            mgs_point(rt, q, v3(255, 235, 170), 0.06f, 0.3f + 0.6f * close, 1, 0);
        }
    }
}

/* kiwi eye: tiny dark dot on the head */
static void draw_kiwi_eye(mgs_rt *rt) {
    for (int sd = -1; sd <= 1; sd += 2) {
        vec3 e = KP(sd * 0.085f, 0.43f, 0.36f);
        mgs_point(rt, e, v3(16, 12, 8), 0.035f, 1.0f, 0, 1);
    }
}

static void render(mgs_app *app, mgs_rt *rt) {
    (void)app;
    mat4 view = m4_look_at(G.cam, G.look, v3(0, 1, 0));
    mgs_rt_camera(rt, &view, &G.proj, G.cam);
    vec3 fogc = v3_lerp(v3(58, 74, 50), v3(16, 20, 30), G.dusk);
    mgs_rt_fog(rt, fogc, 22.0f, FAR);
    mgs_rt_clear_depth(rt);
    draw_terrain(rt);
    draw_vegetation(rt);
    draw_gloom(rt, &view);
    draw_food(rt);

    kpose q = { G.pos, G.yaw, 1.0f, G.step, G.speed, fmaxf(0, G.probe) };
    draw_kiwi(rt, &q);
    draw_kiwi_eye(rt);

    draw_particles(rt);
    draw_godrays(rt);

    /* nightfall: fade the whole frame toward deep blue */
    if (G.dusk > 0.85f) {
        float k = (G.dusk - 0.85f) / 0.15f * 0.45f;
        for (int i = 0; i < rt->w * rt->h; i++) {
            uint32_t c = rt->color[i];
            float r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            rt->color[i] = mgs_rgb(lerpf(r, 10, k), lerpf(g, 14, k), lerpf(b, 28, k));
        }
    }

    /* HUD: a row of kiwi-egg ovals for kai found, a dusk bar */
    if (!G.nohud) {
        int sc = rt->h / 270; if (sc < 1) sc = 1;
        for (int k = 0; k < NFOOD; k++) {
            int x = (6 + k * 8) * sc, y = 6 * sc;
            uint32_t col = k < G.nfound ? 0xF2E2B0 : 0x3A4A36;
            mgs_rect(rt, x + 1 * sc, y, 3 * sc, 6 * sc, col);
            mgs_rect(rt, x, y + 1 * sc, 5 * sc, 4 * sc, col);
        }
        /* dusk meter: sun sinking */
        int bw = 40 * sc, x0 = rt->w - (6 + 40) * sc, y0 = 7 * sc;
        mgs_rect(rt, x0, y0, bw, 3 * sc, 0x2A3426);
        int fill = (int)(bw * (1.0f - G.dusk));
        uint32_t sun = G.dusk > 0.75f ? 0xE0703A : 0xF0C860;
        mgs_rect(rt, x0, y0, fill, 3 * sc, sun);
    }
}

int main(int argc, char **argv) {
    mgs_opts o;
    if (mgs_parse_args(argc, argv, &o)) return 0;
    mgs_app app = { "understorey", init, update, render, 0 };
    return mgs_run(&app, &o);
}
