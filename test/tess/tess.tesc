#version 450
// Levels 4 everywhere: quads 4 x 4, isolines 4 lines of 4 segments.
layout(vertices = 4) out;
layout(location = 3) in vec4 v_color[];
layout(location = 3) out vec4 c_color[];
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    c_color[gl_InvocationID] = v_color[gl_InvocationID];
    gl_TessLevelOuter[0] = 4.0; gl_TessLevelOuter[1] = 4.0; gl_TessLevelOuter[2] = 4.0; gl_TessLevelOuter[3] = 4.0;
    gl_TessLevelInner[0] = 4.0; gl_TessLevelInner[1] = 4.0;
}
