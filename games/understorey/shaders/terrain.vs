layout(location = 0) in vec3 aP;
layout(location = 1) in vec3 aN;
layout(location = 2) in vec2 aM;
out vec3 vP; out vec3 vN; out vec2 vM;
void main() {
    vP = aP; vN = aN; vM = aM;
#ifdef SHADOW
    gl_Position = uLVP * vec4(aP, 1.0);
#else
    gl_Position = uVP * vec4(aP, 1.0);
#endif
}
