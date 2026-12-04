#version 450
layout(set=0,binding=0) uniform texture2D depth_texture;
layout(set=0,binding=1) uniform sampler depth_sampler;
layout(set=0,binding=2) uniform texture2D color_texture;
layout(set=0,binding=3) uniform sampler color_sampler;
layout(push_constant) uniform Constants { vec4 target; vec4 blend; vec4 depth; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    vec3 source=texture(sampler2D(color_texture,color_sampler),varying_uv).rgb;
    float projected=texture(sampler2D(depth_texture,depth_sampler),varying_uv).r*constants.depth.z+constants.depth.w;
    float reciprocal=1.0/projected;
    float selected=reciprocal>=constants.blend.x?constants.blend.w:reciprocal;
    float amount=clamp((selected-constants.blend.w)/constants.blend.z,0.0,1.0)*constants.blend.y;
    output_color=vec4(mix(source,constants.target.rgb,amount),1.0-amount);
}
