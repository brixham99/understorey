in vec3 vP; in vec3 vN; in vec2 vUV; in vec3 vC; in float vSil; in float vFade;
uniform float uPin;
layout(location = 0) out vec4 oC;
void main() {
    float u = vUV.x, s = abs(vUV.y);
    float prof = max(sin(3.14159 * u * (1.45 - 0.45 * u)), 0.0);
    bool keep = s < 0.05 * (1.0 - 0.6 * u);
    float mid = 0.0;
    if (!keep) {
        float f = fract(u * uPin) - 0.5;
        float r = s / max(prof, 1e-3);
        if (r < 1.0) {
            float hw = 0.46 * pow(1.0 - r, 0.5);
            float lobes = 0.78 + 0.22 * cos(r * 6.2831 * 5.0);
            lobes = mix(lobes, 0.9, clamp(fwidth(r) * 8.0, 0.0, 1.0));
            keep = abs(f) < hw * lobes;
            mid = 1.0 - smoothstep(0.0, 0.08, abs(f));
        }
    }
#ifndef SHADOW
    if (vFade < 1.0 && ign(gl_FragCoord.xy) > vFade) discard;   /* no frond slaps the lens */
#endif
    if (!keep) discard;
#ifdef SHADOW
    oC = vec4(1.0);
#else
    vec3 N = gl_FrontFacing ? vN : -vN;
    vec3 V = normalize(uCam.xyz - vP);
    if (dot(N, V) < 0.0) N = -N;
    bool under = dot(N, vN) < 0.0;
    vec3 alb = vC * (0.9 + 0.2 * mid);
    if (under && vSil > 0.5) alb = mix(alb, vec3(0.78, 0.82, 0.74), 0.75);
    alb *= alb;
    float ao = 0.35 + 0.65 * smoothstep(0.0, 0.7, u);
    float sh = shadowAt(vP, N);
    vec3 c = shade(alb, N, sh, ao, 1.1);
    /* sun glowing through the lace when you look toward it */
    float back = pow(max(dot(-V, uSun.xyz), 0.0), 4.0);
    c += alb * uSunCol.rgb * sh * back * vec3(0.6, 0.9, 0.25) * 0.8;
    oC = vec4(c, 1.0);
#endif
}
