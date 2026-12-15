#version 460
// wireframe: triangle -> closed 4-vertex line strip, poly shape STATIC_PER_PRIM (rasterized as lines)
layout(triangles) in;
layout(line_strip, max_vertices = 4) out;
layout(location = 0) in vec4 v_color[];
layout(location = 0) out vec4 g_color;
void main() {
    gl_Position = gl_in[0].gl_Position; g_color = v_color[0]; EmitVertex();
    gl_Position = gl_in[1].gl_Position; g_color = v_color[1]; EmitVertex();
    gl_Position = gl_in[2].gl_Position; g_color = v_color[2]; EmitVertex();
    gl_Position = gl_in[0].gl_Position; g_color = v_color[0]; EmitVertex();
    EndPrimitive();
}
