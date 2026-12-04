#version 450
layout(constant_id=0) const bool alpha_test_enabled=false;
layout(set=0,binding=0) uniform texture2D scene_texture;
layout(set=0,binding=1) uniform sampler scene_sampler;
layout(location=0) in vec2 varying_uv;
layout(location=1) in vec4 varying_color;
layout(location=0) out vec4 output_color;
void main() {
    vec4 color=texture(sampler2D(scene_texture,scene_sampler),varying_uv)*varying_color;
    if(alpha_test_enabled && !(color.a>0.0)) discard;
    output_color=color;
}
