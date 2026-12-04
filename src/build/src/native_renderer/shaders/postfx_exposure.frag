#version 450
layout(set=0,binding=0) uniform texture2D source_texture;
layout(set=0,binding=1) uniform sampler source_sampler;
layout(set=0,binding=2) uniform texture2D previous_texture;
layout(set=0,binding=3) uniform sampler previous_sampler;
layout(push_constant) uniform Constants { vec4 offset; vec4 weights; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    vec3 average=(texelFetch(sampler2D(source_texture,source_sampler),ivec2(0,0),0).rgb+
                  texelFetch(sampler2D(source_texture,source_sampler),ivec2(1,0),0).rgb+
                  texelFetch(sampler2D(source_texture,source_sampler),ivec2(0,1),0).rgb+
                  texelFetch(sampler2D(source_texture,source_sampler),ivec2(1,1),0).rgb)*constants.offset.w;
    float luminance=dot(average.brg,constants.weights.xyz);
    float history=texture(sampler2D(previous_texture,previous_sampler),vec2(0.0)).r;
    output_color=vec4(luminance,luminance,luminance,exp2(constants.weights.w*history)-constants.offset.z);
}
