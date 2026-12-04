#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0; layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2; layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4; layout(location=7) in vec2 uv5;
layout(location=9) in vec4 source_normal;
layout(location=10) in vec4 source_world;
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1;
layout(location=2) out vec4 o2; layout(location=3) out vec4 o3;
layout(location=4) out vec4 o4; layout(location=7) out vec4 o7;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(uv0,uv1);o1=vec4(uv2,uv3);o2=vec4(uv4,uv5);
    o3=source_normal;o4=source_world;o7=unpackUnorm4x8(packed_color);
    // The paired pixel program does not consume the source's o5/o6 exports.
}
