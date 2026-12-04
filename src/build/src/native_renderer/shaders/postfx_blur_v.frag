#version 450
layout(set=0,binding=0) uniform texture2D source_texture;
layout(set=0,binding=1) uniform sampler source_sampler;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
const float weights[7]=float[](0.0044330484,0.0540055856,0.2420362383,0.3990502954,
                               0.2420362383,0.0540055856,0.0044330484);
void main() {
    vec2 texel=1.0/vec2(textureSize(sampler2D(source_texture,source_sampler),0));
    vec4 sum=vec4(0.0);
    for(int i=-3;i<=3;++i) sum+=texture(sampler2D(source_texture,source_sampler),varying_uv+vec2(0,i)*texel)*weights[i+3];
    output_color=sum;
}
