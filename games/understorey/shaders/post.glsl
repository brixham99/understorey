layout(binding = 6) uniform sampler2D uVol;
/* volume, 4 bilinear taps = a 4x4 box: exactly cancels the march's 4x4 Bayer jitter */
vec4 volb(vec2 uv) {
    vec2 t = 1.0 / vec2(textureSize(uVol, 0)), a = uv - 1.5 * t, b = uv + 0.5 * t;
    return (texture(uVol, a) + texture(uVol, b) + texture(uVol, vec2(a.x, b.y)) + texture(uVol, vec2(b.x, a.y))) * 0.25;
}
