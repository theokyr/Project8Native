#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0; layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2; layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4; layout(location=8) in vec3 second_tangent;
layout(location=9) in vec4 source_o3; layout(location=10) in vec4 source_o4;
layout(location=11) in vec4 source_o5; layout(location=12) in vec4 source_o6;
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1;
layout(location=2) out vec4 o2; layout(location=3) out vec4 o3;
layout(location=4) out vec4 o4; layout(location=5) out vec4 o5;
layout(location=6) out vec4 o6; layout(location=7) out vec4 o7;
layout(location=8) out vec4 o8; layout(location=9) out vec4 o9;
layout(location=10) out vec4 o10;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    // Retail EEB6 exports the first pair in o0.zw and packs the other four
    // pairs into o1/o2. o3-o7 retain its two tangent bases and world lanes.
    o0=vec4(0.0,0.0,uv0);o1=vec4(uv1,uv2);o2=vec4(uv3,uv4);
    o3=source_o3;o4=source_o4;o5=source_o5;o6=source_o6;
    o7=vec4(second_tangent,0.0);o8=vec4(0.0);o9=vec4(0.0);
    o10=unpackUnorm4x8(packed_color);
}
