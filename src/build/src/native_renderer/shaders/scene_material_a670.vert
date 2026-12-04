#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0; layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2; layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4; layout(location=7) in vec2 uv5;
layout(location=8) in vec3 second_tangent;
layout(location=9) in vec4 source_o3; layout(location=10) in vec4 source_o4;
layout(location=11) in vec4 source_o5; layout(location=12) in vec4 source_o6;
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1;
layout(location=2) out vec4 o2; layout(location=3) out vec4 o3;
layout(location=4) out vec4 o4; layout(location=5) out vec4 o5;
layout(location=6) out vec4 o6; layout(location=7) out vec4 o7;
layout(location=10) out vec4 o10;
// Pad the interface: the generated pixel stage declares o0..o15, so every location it reads needs a vertex output (VUID-RuntimeSpirv-OpEntryPoint-08743).
layout(location=8) out vec4 o8;layout(location=9) out vec4 o9;layout(location=11) out vec4 o11;layout(location=12) out vec4 o12;layout(location=13) out vec4 o13;layout(location=14) out vec4 o14;layout(location=15) out vec4 o15;
void main() {
 o8=vec4(0.0);o9=vec4(0.0);o11=vec4(0.0);o12=vec4(0.0);o13=vec4(0.0);o14=vec4(0.0);o15=vec4(0.0);
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    o0=vec4(uv0,uv1);o1=vec4(uv2,0.0,0.0);o2=vec4(uv3,uv4);
    o3=source_o3;o4=source_o4;o5=source_o5;o6=source_o6;
    o7=vec4(second_tangent,0.0);o10=unpackUnorm4x8(packed_color);
    // D730 does not consume o8/o9 or the reserved sixth UV pair.
}
