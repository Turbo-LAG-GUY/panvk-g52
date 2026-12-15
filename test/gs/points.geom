#version 460
// point -> 2 points (no gl_PointSize: shaderTessellationAndGeometryPointSize stays off), STATIC_PER_INSTANCE
layout(points) in;
layout(points, max_vertices = 2) out;
layout(location = 0) in vec4 v_color[];
layout(location = 0) out vec4 g_color;
void main() {
    gl_Position = gl_in[0].gl_Position;                         g_color = v_color[0];      EmitVertex();
    gl_Position = gl_in[0].gl_Position + vec4(0.25, 0, 0, 0);   g_color = v_color[0].gbra; EmitVertex();
    EndPrimitive();
}
