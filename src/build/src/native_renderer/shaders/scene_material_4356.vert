#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0; layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2; layout(location=5) in vec2 uv3;
layout(location=9) in vec3 normal; layout(location=10) in vec3 world;
layout(location=11) in vec3 shadow0; layout(location=12) in vec3 shadow1;
layout(location=13) in vec3 binormal; layout(location=14) in vec3 tangent;
layout(location=0) out vec4 o0; layout(location=1) out vec2 o1; layout(location=2) out vec4 o2;
layout(location=3) out vec4 o3; layout(location=4) out vec4 o4;
layout(location=5) out vec4 o5;
layout(location=6) out vec3 o6; layout(location=7) out vec3 o7; layout(location=8) out vec3 o8;
layout(location=9) out vec3 o9; layout(location=10) out vec4 o10;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(0.0,0.0,uv0);o1=uv1;o2=vec4(uv2,uv3);
    o3=vec4(0.0,0.0,0.0,world.x);o4=vec4(0.0,0.0,0.0,world.y);o5=vec4(normal,world.z);
    o8=shadow0;o9=shadow1;o10=unpackUnorm4x8(packed_color);
    o6=binormal;o7=tangent;
    // 226A consumes only the second tangent basis and the world-position w lanes.
}
