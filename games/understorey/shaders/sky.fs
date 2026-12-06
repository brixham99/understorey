/* sky glimpsed through the canopy: drawn only where nothing else was (depth test at the far plane) */
in vec2 vUV;
layout(location = 0) out vec4 oC;
void main() {
    vec4 w = uInvVP * vec4(vUV * 2.0 - 1.0, 1.0, 1.0);
    vec3 rd = normalize(w.xyz / w.w - uCam.xyz);
    float mu = max(dot(rd, uSun.xyz), 0.0);
    vec3 c = mix(vec3(1.35, 1.40, 1.12), vec3(0.62, 0.95, 1.40), pow(clamp(rd.y, 0.0, 1.0), 0.6));
    c *= mix(vec3(1.0), vec3(1.25, 0.72, 0.48), uSun.w) * (1.0 - 0.85 * smoothstep(0.7, 1.0, uSun.w));
    c += uSunCol.rgb * (pow(mu, 6.0) * 0.8 + pow(mu, 400.0) * 10.0);
    oC = vec4(c, 1.0);
}
