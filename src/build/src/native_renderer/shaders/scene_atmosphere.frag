#version 450
layout(constant_id=0) const bool alpha_test_enabled=false;
layout(set=0,binding=0) uniform texture2D color_texture;
layout(set=0,binding=1) uniform sampler color_sampler;
layout(set=0,binding=2) uniform texture2D alpha_texture;
layout(set=0,binding=3) uniform sampler alpha_sampler;
layout(location=0) centroid in vec4 varying_color;
layout(location=1) in vec2 varying_uv0;
layout(location=2) in vec2 varying_uv1;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform AlphaReference {float value;} alpha_reference;
void main() {
    vec2 color_uv=varying_uv0+vec2(0.00146484375)/vec2(textureSize(sampler2D(color_texture,color_sampler),0));
    vec2 alpha_uv=varying_uv1+vec2(0.00146484375)/vec2(textureSize(sampler2D(alpha_texture,alpha_sampler),0));
    vec4 color=textureGrad(sampler2D(color_texture,color_sampler),color_uv,
        dFdxCoarse(color_uv),dFdyCoarse(color_uv))*varying_color;
    color.a*=textureGrad(sampler2D(alpha_texture,alpha_sampler),alpha_uv,
        dFdxCoarse(alpha_uv),dFdyCoarse(alpha_uv)).r;
    if(alpha_test_enabled && !(color.a>alpha_reference.value)) discard;
    output_color=color;
}
