#version 450
layout(constant_id=0) const bool alpha_test_enabled=false;
layout(set=0,binding=0) uniform texture2D scene_texture;
layout(set=0,binding=1) uniform sampler scene_sampler;
layout(push_constant) uniform WorldTextureState {
    vec4 color;
    float alpha_reference;
} state;
layout(location=0) in vec2 varying_uv;
layout(location=1) in vec4 varying_color;
layout(location=0) out vec4 output_color;
void main() {
    // Preserve the source SDK's positive subtexel rounding offset. Near an
    // alpha-test threshold, omitting it can select a different depth surface.
    precise vec2 sample_uv=varying_uv+vec2(1.5/1024.0)/
        vec2(textureSize(sampler2D(scene_texture,scene_sampler),0));
    precise vec4 modulated=texture(sampler2D(scene_texture,scene_sampler),sample_uv)*state.color;
    vec4 color=modulated*varying_color;
    if(alpha_test_enabled && !(color.a>state.alpha_reference)) discard;
    output_color=color;
}
