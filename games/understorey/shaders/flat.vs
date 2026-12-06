layout(location = 0) in vec2 aP;
layout(location = 1) in vec3 aC;
uniform vec2 uScreen;
out vec3 vC;
void main() { vC = aC; gl_Position = vec4(aP / uScreen * 2.0 - 1.0, 0.0, 1.0); gl_Position.y = -gl_Position.y; }
