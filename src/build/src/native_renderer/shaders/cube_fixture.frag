#version 450
layout(set=0,binding=0) uniform textureCube cube_image;
layout(set=0,binding=1) uniform sampler cube_sampler;
layout(location=0) in vec3 direction;
layout(location=0) out vec4 output_color;
void main() {output_color=textureLod(samplerCube(cube_image,cube_sampler),direction,0.0);}
