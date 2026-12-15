#version 460
// pass-through, colour from gl_PrimitiveIDIn (poly computes it from the invocation; restart is step 4)
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) out vec4 g_color;
void main() {
    vec4 c = vec4(float(gl_PrimitiveIDIn & 3) / 3.0, float(gl_PrimitiveIDIn >> 2) / 3.0, 0.5, 1.0);
    gl_Position = gl_in[0].gl_Position; g_color = c; EmitVertex();
    gl_Position = gl_in[1].gl_Position; g_color = c; EmitVertex();
    gl_Position = gl_in[2].gl_Position; g_color = c; EmitVertex();
    EndPrimitive();
}
