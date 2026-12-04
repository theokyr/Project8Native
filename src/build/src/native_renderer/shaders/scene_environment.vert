#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;
layout(location=0) out vec4 color;
layout(location=1) out vec2 out_uv0;
layout(location=2) out vec2 out_uv1;
layout(location=3) out vec2 out_uv2;
void main(){gl_Position=vec4(position.x,-position.y,position.z,position.w);color=unpackUnorm4x8(packed_color);out_uv0=uv0;out_uv1=uv1;out_uv2=uv2;}
