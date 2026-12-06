in vec4 vC; in vec4 vW;
layout(location = 0) out vec4 oC;
void main() {
    vec2 d = gl_PointCoord * 2.0 - 1.0;
    float r = dot(d, d);
    if (r > 1.0) discard;
    float m = vW.w < 0.0 ? 0.03 + 1.6 * shadow1(vW.xyz) : 1.0;
    oC = vec4(m * vC.rgb * (1.0 - r) * (1.0 - r), 1.0);
}
