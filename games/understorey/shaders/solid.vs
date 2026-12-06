layout(location = 0) in vec3 aP;
layout(location = 1) in vec3 aN;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aC;
out vec3 vP; out vec3 vN; out vec2 vUV; out vec3 vC; flat out int vMat;
void main() {
    vec3 P = aP;
    int m = int(aC.a * 255.0 + 0.5);
    if (m == 2 || m == 5) {   /* canopy and palm fronds move in the breeze */
        float t = uCam.w;
        float k = m == 2 ? 0.10 : 0.06;
        P.x += sin(t * 0.9 + P.z * 0.11 + P.y * 0.2) * k * uAmb.w;
        P.z += cos(t * 0.7 + P.x * 0.13) * k * uAmb.w;
    }
    vP = P; vN = aN; vUV = aUV; vC = aC.rgb; vMat = m;
#ifdef SHADOW
    gl_Position = uLVP * vec4(P, 1.0);
#else
    gl_Position = uVP * vec4(P, 1.0);
#endif
}
