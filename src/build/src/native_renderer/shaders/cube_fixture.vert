#version 450
// Authored texture-view fixture. Signed byte directions are independent of
// the texture's face index and texel ordering.
layout(location=0) in vec4 position;
layout(location=1) in uint direction_bytes;
layout(location=0) out vec3 direction;
void main() {
    gl_Position=position;
    direction=vec3(int(direction_bytes<<24)>>24,int(direction_bytes<<16)>>24,int(direction_bytes<<8)>>24);
}
