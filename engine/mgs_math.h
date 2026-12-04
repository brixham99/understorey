/* mgs_math.h - tiny vector / matrix maths for Modern Game Studio.
 * Header-only, column-major mat4 (m[col*4+row]), right-handed, y up. */
#ifndef MGS_MATH_H
#define MGS_MATH_H
#include <math.h>

#define MGS_PI 3.14159265358979f

typedef struct { float x, y, z; } vec3;
typedef struct { float x, y, z, w; } vec4;
typedef struct { float m[16]; } mat4;
typedef struct { float a, b, c, d; } plane;   /* a*x + b*y + c*z + d */

static inline vec3 v3(float x, float y, float z) { vec3 r = { x, y, z }; return r; }
static inline vec3 v3_add(vec3 a, vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 v3_sub(vec3 a, vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 v3_scale(vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline vec3 v3_mul(vec3 a, vec3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline vec3 v3_lerp(vec3 a, vec3 b, float t) { return v3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t); }
static inline float v3_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 v3_cross(vec3 a, vec3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float v3_len(vec3 a) { return sqrtf(v3_dot(a, a)); }
static inline vec3 v3_norm(vec3 a) { float l = v3_len(a); return l > 1e-12f ? v3_scale(a, 1.0f / l) : a; }

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float smoothstepf(float e0, float e1, float x) { float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

static inline mat4 m4_identity(void) { mat4 r = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}; return r; }

static inline mat4 m4_mul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

static inline vec4 m4_xform(const mat4 *m, vec3 p) {
    const float *a = m->m;
    vec4 r = { a[0] * p.x + a[4] * p.y + a[8]  * p.z + a[12],
               a[1] * p.x + a[5] * p.y + a[9]  * p.z + a[13],
               a[2] * p.x + a[6] * p.y + a[10] * p.z + a[14],
               a[3] * p.x + a[7] * p.y + a[11] * p.z + a[15] };
    return r;
}

static inline mat4 m4_perspective(float fovy, float aspect, float zn, float zf) {
    float f = 1.0f / tanf(fovy * 0.5f);
    mat4 r = {{0}};
    r.m[0] = f / aspect; r.m[5] = f;
    r.m[10] = (zf + zn) / (zn - zf); r.m[11] = -1.0f;
    r.m[14] = 2.0f * zf * zn / (zn - zf);
    return r;
}

static inline mat4 m4_look_at(vec3 eye, vec3 at, vec3 up) {
    vec3 f = v3_norm(v3_sub(at, eye));
    vec3 s = v3_norm(v3_cross(f, up));
    vec3 u = v3_cross(s, f);
    mat4 r = m4_identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8]  = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9]  = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -v3_dot(s, eye); r.m[13] = -v3_dot(u, eye); r.m[14] = v3_dot(f, eye);
    return r;
}

/* Gribb/Hartmann frustum planes from a view-projection matrix. */
static inline void m4_frustum(const mat4 *vp, plane out[6]) {
    const float *m = vp->m;
    for (int i = 0; i < 6; i++) {
        int row = i >> 1; float s = (i & 1) ? -1.0f : 1.0f;
        plane p = { m[3] + s * m[row], m[7] + s * m[4 + row], m[11] + s * m[8 + row], m[15] + s * m[12 + row] };
        float l = sqrtf(p.a * p.a + p.b * p.b + p.c * p.c);
        p.a /= l; p.b /= l; p.c /= l; p.d /= l;
        out[i] = p;
    }
}

static inline int sphere_in_frustum(const plane f[6], vec3 c, float r) {
    for (int i = 0; i < 6; i++)
        if (f[i].a * c.x + f[i].b * c.y + f[i].c * c.z + f[i].d < -r) return 0;
    return 1;
}

#endif
