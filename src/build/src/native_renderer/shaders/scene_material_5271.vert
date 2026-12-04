#version 450
layout(location=0) in vec4 position;
layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv;
layout(location=9) in vec4 world_position;
layout(location=0) out vec2 out_uv;
layout(location=1) out vec4 out_world_position;
layout(location=2) out vec4 out_color;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    out_uv=uv;
    out_world_position=world_position;
    out_color=unpackUnorm4x8(packed_color);
}
