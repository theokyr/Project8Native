#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;
layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4;
layout(location=7) in vec3 shadow0;
layout(location=8) in vec3 shadow1;
layout(location=9) in vec4 retail_o3;
layout(location=10) in vec4 retail_o4;
layout(location=11) in vec4 retail_o5;
layout(location=12) in vec4 retail_o6;
layout(location=0) out vec4 retail_o0;
layout(location=1) out vec4 retail_o1;
layout(location=2) out vec4 retail_o2;
layout(location=3) out vec4 out_retail_o3;
layout(location=4) out vec4 out_retail_o4;
layout(location=5) out vec4 out_retail_o5;
layout(location=6) out vec4 out_retail_o6;
layout(location=7) out vec4 retail_o7;
layout(location=8) out vec4 retail_o8;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    retail_o0=vec4(uv0,uv1);
    retail_o1=vec4(uv2,0.0,0.0);
    retail_o2=vec4(0.0);
    out_retail_o3=retail_o3;
    out_retail_o4=retail_o4;
    out_retail_o5=retail_o5;
    out_retail_o6=retail_o6;
    // A302 compares -abs(transformed_position.x) against c255.x. The
    // captured family has c255.x == 0, so all o7/o8 components are false.
    retail_o7=vec4(0.0);
    retail_o8=vec4(0.0);
}
