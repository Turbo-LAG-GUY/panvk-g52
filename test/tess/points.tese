#version 450
layout(quads, equal_spacing, ccw, point_mode) in;
layout(location = 3) in vec4 c_color[];
layout(location = 3) out vec4 t_color;
void main() {
    vec2 uv = gl_TessCoord.xy;
    gl_Position = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, uv.x),
                      mix(gl_in[2].gl_Position, gl_in[3].gl_Position, uv.x), uv.y);
    t_color = mix(mix(c_color[0], c_color[1], uv.x), mix(c_color[2], c_color[3], uv.x), uv.y);
}
