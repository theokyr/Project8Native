#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 pair0;
layout(location=3) in vec2 pair1;
layout(location=4) in vec2 pair2;
layout(location=5) in vec2 pair3;
layout(location=6) in vec2 pair4;
layout(location=7) in vec3 pairs5_6x;
layout(location=8) in vec3 pair6y_normal01;
layout(location=9) in vec4 normal2_position;
layout(location=10) in vec4 flags;
layout(location=0) out vec4 retail_o0;
layout(location=1) out vec4 retail_o1;
layout(location=2) out vec4 retail_o2;
layout(location=3) out vec4 retail_o3;
layout(location=4) out vec4 retail_o4;
layout(location=5) out vec4 retail_o5;
layout(location=6) out vec4 retail_o6;
layout(location=7) out vec4 retail_o7;
layout(location=8) out vec4 retail_o8;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    retail_o0=vec4(pair0,pair1);
    retail_o1=vec4(pair2,pair3);
    retail_o2=vec4(pair4,pairs5_6x.xy);
    retail_o3=vec4(pairs5_6x.z,pair6y_normal01.x,0.0,0.0);
    retail_o4=vec4(pair6y_normal01.yz,normal2_position.x,0.0);
    retail_o5=vec4(normal2_position.yzw,0.0);
    retail_o6=vec4(flags.x,0.0,0.0,0.0);
    retail_o7=vec4(flags.yzw,0.0);
    retail_o8=unpackUnorm4x8(packed_color);
}
