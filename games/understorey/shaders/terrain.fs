in vec3 vP; in vec3 vN; in vec2 vM;
layout(location = 0) out vec4 oC;
#ifdef SHADOW
void main() { oC = vec4(1.0); }
#else
vec2 rot(vec2 v, float a) { float c = cos(a), s = sin(a); return vec2(c * v.x - s * v.y, s * v.x + c * v.y); }
float h21(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
/* one layer of fallen leaves: x mask, y colour pick, z vein */
vec3 leaves(vec2 q, float sc, float seed) {
    vec2 g = q * sc, c = floor(g), f = fract(g) - 0.5;
    float h = h21(c + seed);
    vec2 o = (vec2(h21(c + seed + 3.1), h21(c + seed + 7.7)) - 0.5) * 0.45;
    vec2 l = rot(f - o, h * 6.2831);
    l.y *= 1.8 + h;
    float d = length(l);
    float m = 1.0 - smoothstep(0.40, 0.46, d);
    float vein = (1.0 - smoothstep(0.0, 0.05, abs(l.x))) * m;
    return vec3(m, h21(c + seed + 1.3), vein);
}
void main() {
    vec2 q = vP.xz;
    float px = length(fwidth(q));
    float lod = smoothstep(0.03, 0.09, px);
    vec3 alb = vec3(0.20, 0.13, 0.08);
    float bump = 0.0;
    vec3 L3 = leaves(rot(q, 1.1), 12.0, 9.0), L2 = leaves(q + 11.3, 8.8, 5.0), L1 = leaves(q, 6.2, 0.0);
    alb = mix(alb, mix(vec3(0.34, 0.19, 0.09), vec3(0.50, 0.30, 0.13), L3.y) * (1.0 - 0.25 * L3.z), L3.x); bump += L3.x * 0.3;
    alb = mix(alb, mix(vec3(0.48, 0.29, 0.12), vec3(0.62, 0.42, 0.19), L2.y) * (1.0 - 0.25 * L2.z), L2.x); bump += L2.x * 0.35;
    alb = mix(alb, mix(vec3(0.58, 0.40, 0.18), vec3(0.72, 0.56, 0.30), L1.y * L1.y) * (1.0 - 0.3 * L1.z), L1.x); bump += L1.x * 0.4;
    alb = mix(alb, vec3(0.45, 0.29, 0.14), lod);
    float n1 = n2(q * 0.006 + 0.2), nb = n2(q * 0.05 + 0.6), n4 = n2(q * 0.02 + 0.9);
    alb *= 0.75 + 0.5 * n1;
    /* moss carpets and cushions, more on gentle slopes and in damp hollows */
    float moss = smoothstep(0.46, 0.64, vM.x + (n4 - 0.5) * 0.5 + (vN.y - 0.92) * 1.2);
    /* cushions and tufts up close; litter shows through where the carpet thins */
    float cu = n2(q * 0.35 + 0.3), tf = n2(q * 1.6 + 0.7);
    float mf = cu * 0.6 + tf * 0.4;
    moss *= smoothstep(0.25, 0.5, mf + moss * 0.3);
    vec3 mossC = mix(vec3(0.15, 0.25, 0.07), vec3(0.34, 0.44, 0.11), nb * 0.5 + tf * 0.5) * (0.7 + 0.5 * cu);
    alb = mix(alb, mossC, moss);
    bump = mix(bump, mf * 1.4, moss);
    /* dark damp soil between roots where AO is deep */
    alb *= mix(0.7, 1.0, vM.y);
    alb = alb * alb;
    vec3 N = normalize(vN);
    float b = bump * 0.02 * (1.0 - lod) * moss;
    vec3 dpx = dFdx(vP), dpy = dFdy(vP);
    float bx = dFdx(b), by = dFdy(b);
    vec3 r1 = cross(dpy, N), r2 = cross(N, dpx);
    float det = dot(dpx, r1);
    if (abs(det) > 1e-9) N = normalize(abs(det) * N - sign(det) * (bx * r1 + by * r2));
    float sh = shadowAt(vP, N);
    oC = vec4(shade(alb, N, sh, vM.y, 0.0), 1.0);
}
#endif
