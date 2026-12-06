float shadowAt(vec3 wp, vec3 n) {
    vec3 p = (uLVP * vec4(wp + n * 0.12 + uSun.xyz * 0.06, 1.0)).xyz * 0.5 + 0.5;
    vec2 e = abs(p.xy - 0.5);
    float m = max(e.x, e.y);
    if (m > 0.49) return cookie(wp);
    float t = uShadow.x * 1.6;
    vec2 a = vec2(0.7 * t), c = vec2(a.x, -a.y);
    float s = texture(uShadowMap, vec3(p.xy + a, p.z)) + texture(uShadowMap, vec3(p.xy - a, p.z))
            + texture(uShadowMap, vec3(p.xy + c, p.z)) + texture(uShadowMap, vec3(p.xy - c, p.z));
    return mix(s * 0.25, cookie(wp), smoothstep(0.42, 0.49, m));
}
vec3 shade(vec3 alb, vec3 n, float sh, float ao, float trans) {
    float nl = dot(n, uSun.xyz);
    vec3 sun = uSunCol.rgb * sh;
    vec3 sky = uAmb.rgb * (0.62 + 0.38 * n.y);
    vec3 bounce = vec3(0.10, 0.075, 0.04) * (0.55 - 0.45 * n.y) * (0.3 + 0.25 * uSunCol.g);
    vec3 c = alb * (sun * max(nl, 0.0) + (sky + bounce) * ao);
    c += alb * trans * sun * max(-nl, 0.0) * vec3(0.9, 1.0, 0.42);
    return c;
}
