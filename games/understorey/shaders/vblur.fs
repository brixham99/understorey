in vec2 vUV;
layout(location = 0) out vec4 oC;
void main() { oC = volb(vUV); }   /* runs at the volume's own resolution, so the 4x4 box lines up with its texels */
