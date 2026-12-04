#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4;layout(location=7) in vec2 uv5;
layout(location=8) in vec4 basis0;layout(location=9) in vec4 basis1;layout(location=10) in vec4 basis2;
layout(location=11) in vec3 second0;layout(location=12) in vec3 second1;
layout(location=13) in vec3 cascade0;layout(location=14) in vec3 cascade1;
layout(location=0) out vec4 uv01;layout(location=1) out vec4 uv23;layout(location=2) out vec4 uv45;
layout(location=3) out vec4 binormal_position;layout(location=4) out vec4 tangent_position;layout(location=5) out vec4 normal_position;
layout(location=6) out vec3 second_binormal;layout(location=7) out vec3 second_tangent;
layout(location=8) out vec3 shadow0;layout(location=9) out vec3 shadow1;layout(location=10) out vec4 color;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    uv01=vec4(uv0,uv1);uv23=vec4(uv2,uv3);uv45=vec4(uv4,uv5);
    binormal_position=basis0;tangent_position=basis1;normal_position=basis2;
    second_binormal=second0;second_tangent=second1;shadow0=cascade0;shadow1=cascade1;
    color=unpackUnorm4x8(packed_color);
}
