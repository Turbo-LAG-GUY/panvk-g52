#version 450
// Reads the set-0 SSBO (scale 1.0) so that set 0 is in the TES's used-set mask: the tess frontend then writes the set's
// address into the sysvals directly (bug 4).
layout(quads, equal_spacing, ccw) in;
layout(set = 0, binding = 0, std430) readonly buffer B { vec4 color; vec4 scale; } buf;
layout(location = 3) in vec4 c_color[];
layout(location = 3) out vec4 t_color;
void main() {
    vec2 uv = gl_TessCoord.xy;
    gl_Position = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, uv.x),
                      mix(gl_in[2].gl_Position, gl_in[3].gl_Position, uv.x), uv.y);
    gl_Position.xy *= buf.scale.x;
    t_color = mix(mix(c_color[0], c_color[1], uv.x), mix(c_color[2], c_color[3], uv.x), uv.y);
}
