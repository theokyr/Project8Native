#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0; layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;
layout(location=9) in vec3 normal; layout(location=10) in vec3 world;
layout(location=11) in vec3 shadow0; layout(location=12) in vec3 shadow1;
layout(location=13) in vec3 binormal; layout(location=14) in vec3 tangent;
layout(location=0) out vec4 o0; layout(location=2) out vec4 o2;
layout(location=3) out vec4 o3; layout(location=4) out vec4 o4;
layout(location=5) out vec4 o5; layout(location=8) out vec3 o8;
layout(location=9) out vec3 o9; layout(location=10) out vec4 o10;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(uv0,0.0,0.0);o2=vec4(uv1,uv2);
    o3=vec4(binormal,world.x);o4=vec4(tangent,world.y);o5=vec4(normal,world.z);
    o8=shadow0;o9=shadow1;o10=unpackUnorm4x8(packed_color);
    // F969 does not consume o1, o6/o7, or the shadow interpolators' w lanes.
}
