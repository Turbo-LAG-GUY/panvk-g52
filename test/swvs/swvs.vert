#version 460
#ifdef SELF
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
layout(buffer_reference, std430, buffer_reference_align = 16) buffer Out { vec4 pos; vec4 o0; uvec4 o1; };
layout(buffer_reference, std430, buffer_reference_align = 4) buffer Inv { uint slot[]; };
layout(push_constant) uniform PC { uvec2 dst; uvec2 inv; uint nverts; } pc;
#endif
layout(location = 0) in vec3 a_f;      // R32G32B32_SFLOAT
layout(location = 1) in vec4 a_un;     // R8G8B8A8_UNORM
layout(location = 2) in ivec2 a_s16;   // R16G16_SINT
layout(location = 3) in uint a_inst;   // R32_UINT, per instance
layout(location = 0) out vec4 o0;
layout(location = 1) flat out uvec4 o1;
void main() {
    gl_Position = vec4(a_f, 1.0);
    o0 = a_un;
    o1 = uvec4(gl_VertexIndex, gl_InstanceIndex, (uint(a_s16.x) << 16) | (uint(a_s16.y) & 0xffffu), a_inst);
#ifdef SELF
    uint s = Inv(pc.inv).slot[gl_VertexIndex] + (gl_InstanceIndex - gl_BaseInstance) * pc.nverts;
    uvec2 a = pc.dst; a.x += s * 48u; if (a.x < pc.dst.x) a.y++;
    Out d = Out(a); d.pos = gl_Position; d.o0 = o0; d.o1 = o1;
#endif
}
