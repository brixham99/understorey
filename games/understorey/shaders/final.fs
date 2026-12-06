in vec2 vUV;
layout(binding = 0) uniform sampler2D uA;
layout(binding = 5) uniform sampler2D uB;
uniform float uNight;
layout(location = 0) out vec4 oC;
void main() {
    vec4 v = texture(uVol, vUV);
    vec2 t = 1.3 / vec2(textureSize(uB, 0));
    vec3 bl = texture(uB, vUV).rgb + texture(uB, vUV + t).rgb + texture(uB, vUV - t).rgb + texture(uB, vUV + vec2(t.x, -t.y)).rgb + texture(uB, vUV - vec2(t.x, -t.y)).rgb;
    vec3 c = texture(uA, vUV).rgb * v.a + v.rgb + bl * 0.1;
    c *= 1.25;
    c = clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    c = mix(vec3(l), c, 1.15) + vec3(-0.012, 0.004, 0.014) * (1.0 - l) * (1.0 - l) + vec3(0.025, 0.012, -0.02) * l * l;
    vec2 d = vUV - 0.5;
    c *= 1.0 - dot(d, d) * 0.6;
    c = pow(max(mix(c, vec3(0.012, 0.018, 0.045), uNight), 0.0), vec3(0.4545));
    oC = vec4(c + (ign(gl_FragCoord.xy) - 0.5) / 255.0, 1.0);
}
