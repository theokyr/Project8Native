#version 450
#extension GL_GOOGLE_include_directive : require
#include "ui_dd_abi.glsl"
layout(location=0) in vec2 varying_uv;
layout(location=1) in vec4 varying_color;
layout(location=0) out vec4 output_color;
void main() {
    // Same qualified-reference subtexel rounding policy as the dual UI pair.
    // This is sampler compatibility, not a general hardware texture-unit model.
    precise vec2 bias=vec2(1.5/1024.0)/vec2(textureSize(sampler2D(ui_texture,ui_sampler),0));
    precise vec2 uv=varying_uv+bias;
    precise vec4 sampled=texture(sampler2D(ui_texture,ui_sampler),uv);
    precise vec4 color=sampled*varying_color;
    // This bootstrap admits the captured GREATER comparison only.
    if(alpha_test_enabled && !(color.a>pc.alpha.x)) discard;
    output_color=color;
}
