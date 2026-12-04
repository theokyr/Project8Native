#version 450
layout(location=0) in vec4 position;
layout(location=1) in vec4 retail_o0;
layout(location=2) in vec4 retail_o1;
layout(location=0) invariant out vec4 varying_o0;
layout(location=1) invariant out vec4 varying_o1;
void main() {
    gl_Position=vec4(position.x,-position.y,position.z,position.w);
    varying_o0=retail_o0;
    varying_o1=retail_o1;
}
