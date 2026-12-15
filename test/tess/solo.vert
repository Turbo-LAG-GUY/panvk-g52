#version 450
// Like tess.vert but writes only location 3 (the TES's layout), with a different colour ramp.
layout(push_constant) uniform PC { vec2 off; vec2 size; } pc;
layout(location = 3) out vec4 v_color;
void main() {
    int i = gl_VertexIndex & 3;
    vec2 c = vec2(i & 1, i >> 1);
    gl_Position = vec4(pc.off + c * pc.size, 0, 1);
    v_color = vec4(0.9 - 0.6 * c.y, 0.3 + 0.6 * c.x, 0.25, 1);
}
