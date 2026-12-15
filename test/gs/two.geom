#version 460
// two triangles per input triangle (original + shifted copy with swapped colours): list of 2, STATIC_PER_INSTANCE
layout(triangles) in;
layout(triangle_strip, max_vertices = 6) out;
layout(location = 0) in vec4 v_color[];
layout(location = 0) out vec4 g_color;
const vec4 D = vec4(0.25, 0.375, 0.0, 0.0);
void main() {
    gl_Position = gl_in[0].gl_Position; g_color = v_color[0]; EmitVertex();
    gl_Position = gl_in[1].gl_Position; g_color = v_color[1]; EmitVertex();
    gl_Position = gl_in[2].gl_Position; g_color = v_color[2]; EmitVertex();
    EndPrimitive();
    gl_Position = gl_in[0].gl_Position + D; g_color = v_color[0].bgra; EmitVertex();
    gl_Position = gl_in[1].gl_Position + D; g_color = v_color[1].bgra; EmitVertex();
    gl_Position = gl_in[2].gl_Position + D; g_color = v_color[2].bgra; EmitVertex();
    EndPrimitive();
}
