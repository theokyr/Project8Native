#version 450
#extension GL_GOOGLE_include_directive : require
#include "ui_dual_abi.glsl"
layout(location=0) in vec4 varying_color;
layout(location=1) in vec2 varying_uv0;
layout(location=2) in vec2 varying_uv1;
layout(location=0) out vec4 output_color;
void main() {
    // Match the qualified reference's subtexel rounding policy: positive
    // 1.5/1024 texel bias before normalized sampling. This is reference-policy
    // compatibility, not a claim of an exact hardware texture-unit model.
    precise vec2 bias0=vec2(1.5/1024.0)/vec2(textureSize(sampler2D(ui_texture,ui_sampler),0));
    precise vec2 bias1=vec2(1.5/1024.0)/vec2(textureSize(sampler2D(ui_texture1,ui_sampler1),0));
    precise vec2 uv0=varying_uv0+bias0;
    precise vec2 uv1=varying_uv1+bias1;
    precise vec4 sampled0=texture(sampler2D(ui_texture,ui_sampler),uv0);
    precise vec4 sampled1=texture(sampler2D(ui_texture1,ui_sampler1),uv1);
    // Each audited dp2add repeats the same product and adds pixel c255.x.
    precise vec4 product=vec4(sampled1.rgb,sampled0.a)*varying_color;
    precise vec4 doubled=product+product;
    precise vec4 color=doubled+vec4(pc.pixel_c255.x);
    if(alpha_test_enabled && !(color.a>pc.alpha.x)) discard;
    output_color=color;
}
