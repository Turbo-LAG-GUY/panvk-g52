#version 460
// point -> one triangle (3 vertices, STATIC_PER_PRIM): with IDVS the raster helper pads each instance to 4 vertices
layout(points) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in vec4 v_color[];
layout(location = 0) out vec4 g_color;
void main() {
    vec4 p = gl_in[0].gl_Position;
    gl_Position = p + vec4(-0.1, -0.1, 0, 0); g_color = v_color[0]; EmitVertex();
    gl_Position = p + vec4(0.1, -0.1, 0, 0); g_color = v_color[0].gbra; EmitVertex();
    gl_Position = p + vec4(0.0, 0.1, 0, 0); g_color = v_color[0].brga; EmitVertex();
    EndPrimitive();
}
