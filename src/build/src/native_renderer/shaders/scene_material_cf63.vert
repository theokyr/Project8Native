#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=9) in vec4 source_o1;
layout(location=10) in vec4 source_o2;
layout(location=11) in vec4 source_o3;
layout(location=12) in vec4 source_o4;
layout(location=0) out vec4 o0;
layout(location=1) out vec4 o1;
layout(location=2) out vec4 o2;
layout(location=3) out vec4 o3;
layout(location=4) out vec4 o4;
layout(location=5) out vec4 o5;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(uv0,uv1);o1=source_o1;o2=source_o2;o3=source_o3;o4=source_o4;
    o5=unpackUnorm4x8(packed_color);
}
