#version 460
// Multi-draw cases (step 7a): gs.vert plus a tint from gl_DrawID (6 bits, 2 per channel), so a wrong or missing draw
// index changes the colour. With a GS it runs as the software VS (compute), without one as the hardware VS.
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_off;
layout(location = 0) out vec4 v_color;
void main() {
    gl_Position = vec4(a_pos + a_off, 0.0, 1.0);
    uint id = uint(gl_DrawID);
    vec3 t = vec3(id & 3u, (id >> 2) & 3u, (id >> 4) & 3u) / 3.0;
    v_color = vec4(mix(a_color.rgb, t, 0.5), a_color.a);
}
