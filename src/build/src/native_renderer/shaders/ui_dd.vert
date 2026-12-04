#version 450
#extension GL_GOOGLE_include_directive : require
#include "ui_dd_abi.glsl"
// Host-normalized dwords: float4 position, packed color, float2 UV (28 bytes).
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv;
layout(location=0) out vec2 varying_uv;
layout(location=1) out vec4 varying_color;
void main() {
    // Preserve separate fp32 operations and the scalar previous-result x path.
    precise float scaled_x=position.x*pc.c154.z;
    precise float scaled_y=position.y*pc.c154.w;
    precise float guest_x=scaled_x-pc.c255.x;
    precise float shifted_y=scaled_y-pc.c255.x;
    precise float guest_y=shifted_y*pc.c255.y;
    precise vec3 scaled=vec3(guest_x,guest_y,position.z)*pc.ndc_scale.xyz;
    precise vec3 offset=pc.ndc_offset.xyz*position.w;
    precise vec3 corrected=scaled+offset;
    gl_Position=vec4(corrected,position.w);
    varying_uv=uv;
    vec4 color=unpackUnorm4x8(packed_color).zyxw;
    varying_color=color+color;
}
