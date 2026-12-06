layout(location = 0) in vec3 aT;    /* frond index, u along rachis, side -1/0/1 */
layout(location = 1) in vec4 aI0;   /* base xyz, size */
layout(location = 2) in vec4 aI1;   /* rotation, seed, kind (1 = tree fern), tint */
uniform float uNF;
out vec3 vP; out vec3 vN; out vec2 vUV; out vec3 vC; out float vSil; out float vFade;
void main() {
    float fi = aT.x, u = aT.y, s = aT.z;
    float seed = aI1.y * 997.0, kind = aI1.z;
    float a = aI1.x + fi * 6.2831853 / uNF + (h11(seed + fi * 3.1) - 0.5) * 0.6;
    float size = aI0.w;
    float L = size * (0.8 + 0.4 * h11(seed + fi * 7.7));
    float rise = kind > 0.5 ? 0.20 + 0.40 * h11(seed + fi * 9.1) : 0.38 + 0.30 * h11(seed + fi * 9.1);
    float droop = kind > 0.5 ? 0.62 : 0.48;
    vec3 base = aI0.xyz + vec3(0.0, kind > 0.5 ? size * 0.8 : 0.0, 0.0);
    float ca = cos(a), sa = sin(a);
    vec3 fw = vec3(ca, 0.0, sa), sd = vec3(-sa, 0.0, ca);
    float t = uCam.w;
    float w = sin(t * 1.3 + aI0.x * 0.21 + aI0.z * 0.17 + fi) * 0.6 + sin(t * 2.9 + seed) * 0.25;
    vec3 P = base + fw * L * u + vec3(0.0, L * (rise * u - droop * u * u), 0.0);
    vec3 T = normalize(fw + vec3(0.0, rise - 2.0 * droop * u, 0.0));
    float pw = L * (kind > 0.5 ? 0.21 : 0.27);
    vec3 E = (sd * s * 0.84 + fw * abs(s) * 0.38) * pw + vec3(0.0, -0.22 * pw * abs(s), 0.0);
    vec3 B = normalize(sd * (s == 0.0 ? 1.0 : s) * 0.84 + fw * 0.38 - vec3(0.0, 0.22, 0.0));
    vec3 Nn = normalize(cross(T, B)); if (Nn.y < 0.0) Nn = -Nn;
    P += E;
    /* breeze, strongest at the tips */
    P += (sd * w * 0.09 + vec3(0.05, 0.0, 0.03) * w) * L * u * u * uAmb.w;
    /* fronds part around the kiwi as it pushes through */
    vec3 dk = P - uKiwi.xyz; dk.y = 0.0;
    float dd = length(dk);
    float push = (1.0 - smoothstep(0.4, 1.9, dd)) * u;
    P += normalize(dk + vec3(1e-4)) * push * 0.6 + vec3(0.0, -push * 0.5, 0.0);
#ifndef SHADOW
    /* and bow away from the lens so none fills the screen */
    vec3 dc = P - uCam.xyz; dc.y = 0.0;
    float pc = (1.0 - smoothstep(0.3, 2.2, length(dc))) * u;
    P += normalize(dc + vec3(1e-4)) * pc * 0.9 + vec3(0.0, -pc * 0.4, 0.0);
#endif
    vP = P; vN = Nn; vUV = vec2(u, s);
    float tint = aI1.w;
    vec3 young = kind > 0.5 ? vec3(0.42, 0.58, 0.20) : vec3(0.50, 0.66, 0.24);
    vec3 old = kind > 0.5 ? vec3(0.17, 0.33, 0.12) : vec3(0.20, 0.38, 0.13);
    vC = mix(old, young, clamp(tint * 0.8 + h11(seed + fi) * 0.4 + u * 0.25, 0.0, 1.0));
    vSil = (kind < 0.5 && tint > 0.62) ? 1.0 : 0.0;   /* ponga: silver undersides */
    vFade = smoothstep(0.35, 0.7, length(P - uCam.xyz));
#ifdef SHADOW
    gl_Position = uLVP * vec4(P, 1.0);
#else
    gl_Position = uVP * vec4(P, 1.0);
#endif
}
