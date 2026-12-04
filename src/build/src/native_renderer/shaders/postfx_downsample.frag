#version 450
layout(set=0,binding=0) uniform texture2D source_texture;
layout(set=0,binding=1) uniform sampler source_sampler;
layout(push_constant) uniform Constants { vec4 weight; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    vec4 sum=vec4(0.0);
    vec2 texel=1.0/vec2(textureSize(sampler2D(source_texture,source_sampler),0));
    // FE4C samples a centered 4x4 footprint with half-texel offsets.
    // c255.x supplies the normalization; it is CPU state, not an ABI constant.
    for(int y=0;y<4;++y) for(int x=0;x<4;++x)
        sum+=texture(sampler2D(source_texture,source_sampler),varying_uv+(vec2(x,y)-1.5)*texel);
    output_color=sum*constants.weight.x;
}
