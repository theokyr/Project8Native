#version 450
layout(location=0) in vec4 position;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;
layout(location=5) in vec2 uv3;
layout(location=6) in vec2 transformed_uv4;
layout(location=7) in vec3 shadow0;
layout(location=8) in vec3 shadow1;
layout(location=9) in vec4 source_o3;
layout(location=10) in vec4 source_o4;
layout(location=11) in vec4 source_o5;
layout(location=12) in vec4 source_o6;
layout(location=0) out vec4 o0;
layout(location=1) out vec4 o1;
layout(location=2) out vec4 o2;
layout(location=3) out vec4 o3;
layout(location=4) out vec4 o4;
layout(location=5) out vec4 o5;
layout(location=6) out vec4 o6;
layout(location=7) out vec4 o7;
layout(location=8) out vec4 o8;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(uv0,uv1);
    o1=vec4(uv2,uv3);
    o2=vec4(transformed_uv4,0.0,0.0);
    o3=source_o3;o4=source_o4;o5=source_o5;
    // Retail writes o6.xyz and leaves its initialized w at zero. The packed
    // normal dot travels in the source_o6.w carrier to o7.w instead.
    o6=vec4(source_o6.xyz,0.0);
    o7=vec4(shadow0,source_o6.w);o8=vec4(shadow1,1.0);
}
