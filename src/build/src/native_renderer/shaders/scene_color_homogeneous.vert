#version 450
layout(location=0) in vec4 position;
layout(location=1) in vec4 color;
layout(location=0) out vec4 varying_color;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    varying_color=color;
}
