#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0; layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2; layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4; layout(location=7) in vec2 uv5;
layout(location=8) in vec2 uv6;
layout(location=9) in vec3 normal; layout(location=10) in vec3 world;
layout(location=11) in vec3 shadow0; layout(location=12) in vec3 shadow1;
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1;
layout(location=2) out vec4 o2; layout(location=3) out vec2 o3;
layout(location=4) out vec3 o4; layout(location=5) out vec3 o5;
layout(location=6) out vec3 o6; layout(location=7) out vec3 o7;
layout(location=8) out vec4 o8;
// Pad the interface: the generated pixel stage declares o0..o15, so every location it reads needs a vertex output (VUID-RuntimeSpirv-OpEntryPoint-08743).
layout(location=9) out vec4 o9;layout(location=10) out vec4 o10;layout(location=11) out vec4 o11;layout(location=12) out vec4 o12;layout(location=13) out vec4 o13;layout(location=14) out vec4 o14;layout(location=15) out vec4 o15;
void main() {
 o9=vec4(0.0);o10=vec4(0.0);o11=vec4(0.0);o12=vec4(0.0);o13=vec4(0.0);o14=vec4(0.0);o15=vec4(0.0);
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(uv0,uv1);o1=vec4(uv2,uv3);o2=vec4(uv4,uv5);o3=uv6;
    o4=normal;o5=world;o6=shadow0;o7=shadow1;o8=unpackUnorm4x8(packed_color);
}
