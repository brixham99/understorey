layout(location = 0) in vec4 aP;
layout(location = 1) in vec4 aC;
out vec4 vC; out vec4 vW;
void main() {
    vec4 c = uVP * vec4(aP.xyz, 1.0);
    gl_Position = c;
    float px = aP.w * uRes.z * uRes.y / max(c.w, 0.05);
    gl_PointSize = clamp(px, 1.5, 12.0);
    float a = abs(aC.a);
    a *= min(1.0, px * px / 2.25);
    vC = vec4(aC.rgb * a, 1.0);
    vW = vec4(aP.xyz, aC.a);   /* motes catch the light only in sun: shadow tested per fragment */
}
