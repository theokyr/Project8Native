#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=0) out vec2 varying_uv;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,1.0);
    varying_uv=uv;
}
