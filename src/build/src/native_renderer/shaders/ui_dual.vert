#version 450
#extension GL_GOOGLE_include_directive : require
#include "ui_dual_abi.glsl"
// Audited 8AD8 pair: float4 position, packed color, two float2 UVs.
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=0) out vec4 varying_color;
layout(location=1) out vec2 varying_uv0;
layout(location=2) out vec2 varying_uv1;
void main() {
    precise float scaled_x=position.x*pc.c154.z;
    precise float scaled_y=position.y*pc.c154.w;
    precise float guest_x=scaled_x-pc.c255.x;
    precise float shifted_y=scaled_y-pc.c255.x;
    precise float guest_y=shifted_y*pc.c255.y;
    precise vec3 scaled=vec3(guest_x,guest_y,position.z)*pc.ndc_scale.xyz;
    precise vec3 offset=pc.ndc_offset.xyz*position.w;
    precise vec3 corrected=scaled+offset;
    gl_Position=vec4(corrected,position.w);
    varying_color=unpackUnorm4x8(packed_color).zyxw;
    varying_uv0=uv0;
    varying_uv1=uv1;
}
