#version 450
layout(set=0,binding=0) uniform texture2D alpha_texture;
layout(set=0,binding=1) uniform sampler alpha_sampler;
layout(push_constant) uniform PushConstants { float alpha_reference; } pc;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    // The depth packet stores this pair's guest UV components in reverse order.
    if(!(texture(sampler2D(alpha_texture,alpha_sampler),varying_uv.yx).a>pc.alpha_reference)) discard;
    output_color=vec4(0.0);
}
