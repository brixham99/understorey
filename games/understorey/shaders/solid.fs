in vec3 vP; in vec3 vN; in vec2 vUV; in vec3 vC; flat in int vMat;
layout(location = 0) out vec4 oC;
float comb(vec2 uv, float n) {
    float r = abs(uv.y);
    float prof = sin(3.14159 * clamp(uv.x * 1.15, 0.0, 1.0));
    if (r < 0.07) return 1.0;
    if (r > prof) return 0.0;
    float f = fract(uv.x * n + r * 0.6) - 0.5;
    return abs(f) < 0.32 * (1.0 - 0.6 * r / max(prof, 0.01)) ? 1.0 : 0.0;
}
float holes(vec3 p) { return n2(p.xz * 0.07 + p.y * 0.05) * 0.55 + n2(p.xy * 0.21 + p.z * 0.13) * 0.45; }
void main() {
    int m = vMat;
    if (m == 2) { if (holes(vP) < 0.43) discard; }
    else if (m == 5) { if (comb(vUV, 22.0) < 0.5) discard; }
    else if (m == 7) {          /* fur shell: hair strands running along the body */
        float lvl = vC.b > 0.8 ? 2.0 : 1.0;
        float s = n2(vec2(vUV.y * 7.0, vUV.x * 2.0 + lvl * 0.23)) * 0.5 + n2(vec2(vUV.y * 17.0, vUV.x * 5.0 + 0.5)) * 0.5;
        if (s < 0.50 + 0.07 * lvl) discard;
    }
#ifdef SHADOW
    oC = vec4(1.0);
#else
    vec3 N = normalize(vN);
    if (!gl_FrontFacing && (m == 2 || m == 5 || m == 0)) N = -N;
    vec3 V = normalize(uCam.xyz - vP);
    if (m == 5 && dot(N, V) < 0.0) N = -N;
    vec3 alb = vC;
    float trans = 0.0, ao = 1.0, spec = 0.0, rimk = 0.0;
    if (m == 1) {           /* bark: furrows, moss on the shady lower trunk, pale lichen */
        float u = vUV.x, h = vUV.y;
        float wob = n2(vec2(u, h * 0.012 + 0.1));
        float fur = abs(sin((u * 9.0 + wob * 3.0) * 6.2831));
        alb *= mix(0.55, 1.08, smoothstep(0.1, 0.6, fur));
        alb *= 0.85 + 0.3 * n2(vec2(u * 2.0, h * 0.05 + 0.3));
        float moss = smoothstep(0.50, 0.66, n2(vec2(u, h * 0.018 + 0.9)) + 0.25 * (1.0 - smoothstep(0.0, 6.0, h)) + 0.15 * (-dot(N, uSun.xyz)));
        alb = mix(alb, vec3(0.20, 0.26, 0.12), moss);
        float lich = smoothstep(0.70, 0.74, n2(vec2(u * 2.0, h * 0.09 + 0.6)));
        alb = mix(alb, vec3(0.62, 0.66, 0.54), lich * 0.7);
        ao = mix(0.55, 1.0, smoothstep(0.0, 3.0, h));
    } else if (m == 2) {    /* canopy leaves */
        float v = n2(vP.xz * 0.05 + vP.y * 0.03);
        alb *= 0.75 + 0.5 * v;
        float edge = smoothstep(0.43, 0.52, holes(vP));
        alb *= 0.75 + 0.25 * edge;
        trans = 0.75; ao = 0.6 + 0.4 * clamp(N.y + 0.6, 0.0, 1.0);
        N = normalize(N + (vec3(n2(vP.xy * 0.13), v, n2(vP.zy * 0.13 + 0.6)) - 0.5) * 1.2);
    } else if (m == 3) {    /* tree-fern trunk: matted fibre and old frond scars */
        float f = n2(vec2(vUV.x * 2.0, vUV.y * 0.05 + 0.4));
        float sc = smoothstep(0.6, 0.8, n2(vec2(vUV.x, vUV.y * 0.25 + 0.7)));
        alb *= (0.6 + 0.7 * f) * (1.0 - 0.35 * sc);
        ao = 0.7;
    } else if (m == 4) {    /* nikau: grey-green with leaf-scar rings */
        float ring = smoothstep(0.82, 1.0, abs(sin(vUV.y * 9.0)));
        alb *= (1.0 - 0.35 * ring) * (0.9 + 0.2 * n2(vec2(vUV.x, vUV.y * 0.05 + 0.2)));
    } else if (m == 5) {    /* palm / skirt fronds */
        alb *= 0.85 + 0.3 * h11(floor(vUV.x * 22.0) + vP.x);
        trans = 0.8;
    } else if (m == 6 || m == 7) {   /* kiwi plumage: shaggy streaks of dark brown and tan */
        float st = n2(vec2(vUV.y * 6.0, vUV.x * 1.6 + 0.5)) * 0.5 + n2(vec2(vUV.y * 15.0, vUV.x * 4.5 + 0.8)) * 0.5;
        vec3 dark = vec3(0.30, 0.20, 0.11), tan = vec3(0.64, 0.49, 0.31);
        alb = mix(dark, tan, smoothstep(0.30, 0.85, st) * 0.75);
        alb = mix(alb, alb * vec3(1.05, 1.0, 0.92) + 0.04, smoothstep(0.1, -0.6, N.y));   /* paler, greyer belly */
        if (m == 7) alb *= 1.08;
        rimk = 1.0;
        ao = 0.8 + 0.2 * clamp(N.y, 0.0, 1.0);
    } else if (m == 8) {    /* beak: ivory, darker slit nostrils at the very tip */
        float s = vUV.y / 0.6;
        alb = mix(vec3(0.86, 0.80, 0.64), vec3(0.74, 0.66, 0.52), s);
        float side = abs(vUV.x - 0.25) < 0.08 || abs(vUV.x - 0.75) < 0.08 ? 1.0 : 0.0;
        alb *= 1.0 - 0.7 * side * step(0.90, s) * step(s, 0.96);
        spec = 0.25;
    } else if (m == 9) {    /* legs and feet: pale and scaled */
        alb *= 0.85 + 0.15 * smoothstep(0.3, 0.7, abs(sin(vUV.y * 140.0)));
        spec = 0.1;
    } else if (m == 10) {   /* eye */
        alb = vec3(0.025, 0.02, 0.018); spec = 1.0;
    } else if (m == 11) {   /* disturbed litter: dark soil with leaf flecks */
        float f = n2(vP.xz * 0.3);
        alb = mix(vec3(0.22, 0.14, 0.08), vec3(0.55, 0.36, 0.17), smoothstep(0.5, 0.7, f));
    } else if (m == 12) {
        alb = vec3(0.12, 0.09, 0.07);
    } else if (m == 13) {   /* nikau crownshaft: smooth bulging green */
        alb *= 0.9 + 0.2 * n2(vP.xy * 0.4);
    }
    alb = alb * alb;
    float sh = shadowAt(vP, N);
    vec3 c = shade(alb, N, sh, ao, trans);
    if (spec > 0.0) {
        vec3 H = normalize(V + uSun.xyz);
        c += uSunCol.rgb * sh * spec * pow(max(dot(N, H), 0.0), m == 10 ? 90.0 : 30.0) * (m == 10 ? 2.5 : 0.6);
        if (m == 10) c += vec3(0.5) * pow(max(dot(N, normalize(V + vec3(0.0, 0.6, 0.0))), 0.0), 60.0);   /* catchlight */
    }
    if (rimk > 0.0) {       /* soft rim so the kiwi reads against the forest */
        float rim = pow(1.0 - max(dot(N, V), 0.0), 2.5);
        c += rim * (uSunCol.rgb * (0.2 + 0.5 * sh) * vec3(1.0, 0.8, 0.55) * 0.35 + uAmb.rgb * 0.5) * alb * 4.0;
    }
    oC = vec4(c, 1.0);
#endif
}
