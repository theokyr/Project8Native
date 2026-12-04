#version 450
layout(set=0,binding=0) uniform texture2D color_texture;
layout(set=0,binding=1) uniform sampler color_sampler;
layout(set=0,binding=2) uniform texture2D depth_texture;
layout(set=0,binding=3) uniform sampler depth_sampler;
layout(push_constant) uniform Constants { vec4 threshold; vec4 projection; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    vec3 source=texture(sampler2D(color_texture,color_sampler),varying_uv).rgb;
    precise vec3 bright=clamp(source-constants.threshold.rgb,0.0,1.0);
    // The retained c255=(1,0,0,0) domain sums B, R, then G. The two
    // predicates are nested: the inner predicate tests W, not signal < W.
    precise float blue_red=bright.b+bright.r;
    precise float signal=blue_red+bright.g;
    precise vec3 rgb=vec3(0.0);
    if(signal>0.0) {
        rgb=source;
        if(constants.threshold.w>0.0) {
            float depth=texture(sampler2D(depth_texture,depth_sampler),varying_uv).r;
            // Preserve the recovered FP32 multiply/add and two reciprocals.
            // In particular, the denominator uses sampled depth, not UV.y.
            precise float reciprocal_threshold=1.0/constants.threshold.w;
            precise float depth_product=depth*constants.projection.z;
            precise float denominator=depth_product+constants.projection.w;
            precise float reciprocal_depth=1.0/denominator;
            precise float scale=reciprocal_threshold*reciprocal_depth;
            rgb=source*scale;
        }
    }
    output_color=vec4(rgb,1.0);
}
