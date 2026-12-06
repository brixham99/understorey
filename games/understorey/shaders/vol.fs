/* low-res volumetrics: haze, drifting mist pockets in hollows, sun shafts through the shadow map; out rgb inscatter, a transmittance */
in vec2 vUV;
layout(binding = 3) uniform highp sampler2D uDepth;
layout(binding = 4) uniform highp sampler2D uHeight;
layout(location = 0) out vec4 oC;
const float bayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
void main() {
    float d = texture(uDepth, vUV).r;
    vec4 wp4 = uInvVP * vec4(vUV * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    vec3 ro = uCam.xyz, rd = wp4.xyz / wp4.w - ro;
    float dist = d >= 1.0 ? 600.0 : length(rd);
    rd = normalize(rd);
    float maxd = min(dist, 60.0);
    vec3 pe = ro + rd * maxd;
    vec2 h0 = texture(uHeight, (ro.xz + uRes.w) / (2.0 * uRes.w)).rg;
    vec2 h1 = texture(uHeight, (pe.xz + uRes.w) / (2.0 * uRes.w)).rg;
    vec3 l0 = (uLVP * vec4(ro, 1.0)).xyz * 0.5 + 0.5, l1 = (uLVP * vec4(pe, 1.0)).xyz * 0.5 + 0.5;
    float mu = dot(rd, uSun.xyz);
    float ph = 0.0329 / pow(1.3844 - 1.24 * mu, 1.5) + 0.04;
    vec3 sunIn = uSunCol.rgb * ph * 3.2;
    ivec2 ip = ivec2(gl_FragCoord.xy) & 3;
    float j = fract((bayer[ip.y * 4 + ip.x] + 0.5) / 16.0 + uShadow.z * 0.618);
    vec3 drift = vec3(uCam.w * 0.0009, 0.0, uCam.w * 0.0005);
    const float NS = 8.0;
    float st = maxd / NS;
    vec3 Ls = vec3(0.0); float T = 1.0;
    for (float i = 0.0; i < NS; i += 1.0) {
        float f = (i + j) / NS;
        vec3 p = mix(ro, pe, f);
        vec2 hh = mix(h0, h1, f);
        float pocket = smoothstep(0.40, 0.66, n3(p * vec3(0.0045, 0.010, 0.0045) + drift) + hh.g * 0.06);
        float dens = 0.0022 + uSunCol.w * pocket * exp(-max(p.y - hh.r, 0.0) * 0.45) * 0.10;
        float vis = texture(uShadowMap, mix(l0, l1, f));
        float e = dens * st;
        Ls += T * e * (sunIn * vis + uFog.rgb);
        T *= exp(-e);
    }
    float Tr = exp(-max(dist - maxd, 0.0) * uFog.w);
    Ls += T * (1.0 - Tr) * (uFog.rgb * 1.1 + sunIn * 0.08);
    oC = vec4(Ls, T * Tr);
}
