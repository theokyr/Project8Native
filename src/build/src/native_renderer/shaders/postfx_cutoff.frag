#version 450
layout(set=0,binding=0) uniform texture2D source_texture;
layout(set=0,binding=1) uniform sampler source_sampler;
layout(set=0,binding=2) uniform texture2D cutoff_texture;
layout(set=0,binding=3) uniform sampler cutoff_sampler;
layout(push_constant) uniform Constants { vec4 color; vec4 cutoff; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    precise vec4 source=texture(sampler2D(source_texture,source_sampler),varying_uv)*constants.color;
    float exposure=texture(sampler2D(cutoff_texture,cutoff_sampler),vec2(0.0)).a;
    precise float mask=clamp(constants.cutoff.x-exposure,0.0,1.0);
    precise vec3 rgb=source.rgb*mask;
    // The scalar export preserves modulated source alpha. It is independent
    // of the RGB cutoff and supplies the captured SRC_ALPHA blend factor.
    output_color=vec4(rgb,source.a);
}
