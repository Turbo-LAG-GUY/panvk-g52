#version 450
// Corner gl_VertexIndex & 3 of a square: (0,0) (1,0) (0,1) (1,1), placed by the push constants (NDC offset + size).
// Locations 0-2 are dummies so that this stage's output layout differs from the TES's (only location 3), which makes a
// stale VS<->FS link visible (bug 2). The colour is affine in (u, v), so bilinear = linear: the tessellator's diagonals
// do not change the picture.
layout(push_constant) uniform PC { vec2 off; vec2 size; } pc;
layout(location = 0) out vec4 o0;
layout(location = 1) out vec4 o1;
layout(location = 2) out vec4 o2;
layout(location = 3) out vec4 v_color;
void main() {
    int i = gl_VertexIndex & 3;
    vec2 c = vec2(i & 1, i >> 1);
    gl_Position = vec4(pc.off + c * pc.size, 0, 1);
    o0 = vec4(0.1); o1 = vec4(0.2); o2 = vec4(0.3);
    v_color = vec4(0.2 + 0.7 * c.x, 0.2 + 0.7 * c.y, 0.9 - 0.35 * c.x - 0.35 * c.y, 1);
}
