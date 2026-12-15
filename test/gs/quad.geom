#version 460
// point -> quad: one 4-vertex strip per point, poly shape STATIC_PER_PRIM
layout(points) in;
layout(triangle_strip, max_vertices = 4) out;
layout(location = 0) in vec4 v_color[];
layout(location = 0) out vec4 g_color;
const float S = 0.15;
void main() {
    vec4 p = gl_in[0].gl_Position, c = v_color[0];
    gl_Position = p + vec4(-S, -S, 0, 0); g_color = c;                                  EmitVertex();
    gl_Position = p + vec4( S, -S, 0, 0); g_color = vec4(c.rg * 0.5, 1.0, 1.0);          EmitVertex();
    gl_Position = p + vec4(-S,  S, 0, 0); g_color = vec4(1.0, c.gb * 0.5, 1.0);          EmitVertex();
    gl_Position = p + vec4( S,  S, 0, 0); g_color = vec4(c.r, 1.0, c.b * 0.25, 1.0);     EmitVertex();
    EndPrimitive();
}
