#version 460
// Shared by every case. Per-vertex position + unorm8 colour (binding 0), per-instance offset (binding 1),
// so the software VS has to fetch both kinds of attribute.
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_off;
layout(location = 0) out vec4 v_color;
void main() {
    gl_Position = vec4(a_pos + a_off, 0.0, 1.0);
    v_color = a_color;
}
