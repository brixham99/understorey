precision highp float;
precision highp int;
precision highp sampler3D;
precision highp sampler2DShadow;
layout(std140, binding = 0) uniform Frame {
    mat4 uVP; mat4 uLVP; mat4 uInvVP;
    vec4 uCam;      /* xyz eye, w time */
    vec4 uSun;      /* xyz toward sun, w dusk */
    vec4 uSunCol;   /* rgb sun radiance, w mist amount */
    vec4 uAmb;      /* rgb sky ambient, w wind */
    vec4 uFog;      /* rgb haze radiance, w far haze density */
    vec4 uShadow;   /* x 1/size, y half box, z frame, w unused */
    vec4 uKiwi;     /* xyz kiwi, w probe */
    vec4 uRes;      /* xy internal res, z proj[1][1], w EXT */
};
layout(binding = 1) uniform highp sampler2DShadow uShadowMap;
layout(binding = 2) uniform highp sampler3D uNoise;
layout(binding = 7) uniform highp sampler2D uNoise2;
float n3(vec3 p) { return texture(uNoise, p).r; }
float n2(vec2 p) { return texture(uNoise2, p).r; }
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
float h11(float x) { return fract(sin(x * 127.1) * 43758.5453); }
/* sun filtered through the canopy far beyond the shadow map: a projected leaf cookie */
float cookie(vec3 wp) {
    vec2 q = wp.xz + uSun.xz / max(uSun.y, 0.1) * (26.0 - wp.y);
    float a = n2(q * 0.012) * 0.65 + n2(q * 0.045 + 0.71) * 0.35;
    return smoothstep(0.50, 0.64, a);
}
float shadow1(vec3 wp) {
    vec3 p = (uLVP * vec4(wp, 1.0)).xyz * 0.5 + 0.5;
    vec2 e = abs(p.xy - 0.5);
    if (max(e.x, e.y) > 0.49) return cookie(wp);
    return texture(uShadowMap, p);
}
