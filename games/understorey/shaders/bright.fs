in vec2 vUV;
layout(binding = 0) uniform sampler2D uSrc;
layout(location = 0) out vec4 oC;
void main() {
    vec2 t = 1.0 / vec2(textureSize(uSrc, 0));
    vec3 c = (texture(uSrc, vUV + t).rgb + texture(uSrc, vUV - t).rgb + texture(uSrc, vUV + vec2(t.x, -t.y)).rgb + texture(uSrc, vUV - vec2(t.x, -t.y)).rgb) * 0.25;
    vec4 v = texture(uVol, vUV);
    c = c * v.a + v.rgb;
    oC = vec4(c * smoothstep(0.9, 2.2, max(c.r, max(c.g, c.b))), 1.0);
}
