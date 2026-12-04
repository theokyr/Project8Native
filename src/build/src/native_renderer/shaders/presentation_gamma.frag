#version 450
layout(set=0,binding=0) uniform texture2D source_texture;
layout(set=0,binding=1) uniform sampler source_sampler;
layout(set=0,binding=2) uniform texture2D gamma_texture;
layout(set=0,binding=3) uniform sampler gamma_sampler;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    uvec3 index=uvec3(texture(sampler2D(source_texture,source_sampler),varying_uv).rgb*255.0+0.5);
    output_color=vec4(texelFetch(sampler2D(gamma_texture,gamma_sampler),ivec2(index.r,0),0).r,
                      texelFetch(sampler2D(gamma_texture,gamma_sampler),ivec2(index.g,0),0).g,
                      texelFetch(sampler2D(gamma_texture,gamma_sampler),ivec2(index.b,0),0).b,1.0);
}
