#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=0) out vec4 varying_color;
layout(location=1) out vec2 varying_uv0;
layout(location=2) out vec2 varying_uv1;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    varying_color=unpackUnorm4x8(packed_color);
    varying_uv0=uv0;
    varying_uv1=uv1;
}
