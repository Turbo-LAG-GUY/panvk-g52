#version 450
// The colour comes from the set-0 SSBO, read through the descriptor set address (a sysval on v7).
layout(set = 0, binding = 0, std430) readonly buffer B { vec4 color; vec4 scale; } buf;
layout(location = 0) out vec4 o;
void main() { o = buf.color; }
