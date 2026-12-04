#version 450
layout(location=0) in vec4 position;layout(location=1) in uint packed_color;layout(location=9) in vec4 source_o1;layout(location=10) in vec4 source_o2;layout(location=11) in vec4 source_o3;layout(location=0) out vec4 o0;layout(location=1) out vec4 o1;layout(location=2) out vec4 o2;layout(location=3) out vec4 o3;
void main(){gl_Position=vec4(position.x,-position.y,position.z,position.w);o0=unpackUnorm4x8(packed_color);o1=source_o1;o2=source_o2;o3=source_o3;}
