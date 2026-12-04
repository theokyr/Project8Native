#version 450
// Retail A564 exports the transformed directions in o2--o4, the world
// projection in o5, shadow projections in o6/o7, and vertex color in o8.
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;
layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4;
layout(location=7) in vec3 shadow0;
layout(location=8) in vec3 shadow1;
layout(location=9) in vec4 input_o2;
layout(location=10) in vec4 input_o3;
layout(location=11) in vec4 input_o4;
layout(location=12) in vec4 input_o5;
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
    retail_o0=vec4(uv0,uv1);
    retail_o1=vec4(uv2,0.0,0.0);
    // The packet carries the three transformed directions and material-space
    // position W lanes in the same order as the A564 o2--o4 exports.
    retail_o2=input_o2;
    retail_o3=input_o3;
    retail_o4=input_o4;
    retail_o5=vec4(input_o5.xyz,0.0);
    retail_o6=vec4(shadow0,input_o5.w);
    retail_o7=vec4(shadow1,0.0);
    retail_o8=unpackUnorm4x8(packed_color);
}
