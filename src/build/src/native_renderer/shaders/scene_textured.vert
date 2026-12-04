#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv;
layout(location=0) out vec2 varying_uv;
layout(location=1) out vec4 varying_color;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    varying_uv=uv;
    varying_color=unpackUnorm4x8(packed_color);
}
