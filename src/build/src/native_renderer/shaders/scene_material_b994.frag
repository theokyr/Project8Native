#version 450
layout(set=0,binding=0) uniform texture2D scene_texture;
layout(set=0,binding=1) uniform sampler scene_sampler;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants {uvec4 bits[];} constants;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
layout(location=0) in vec2 varying_uv;
layout(location=1) in vec4 varying_color;
layout(location=0) out vec4 output_color;
void main() {
    vec2 uv=varying_uv+vec2(1.5/1024.0)/vec2(textureSize(sampler2D(scene_texture,scene_sampler),0));
    vec4 surface=texture(sampler2D(scene_texture,scene_sampler),uv)*uintBitsToFloat(constants.bits[0]);
    // Vertex alpha is not an operand of the source pixel program.
    if(raster.alpha_enabled!=0u && !(surface.a>raster.alpha_reference))discard;
    output_color=vec4(surface.rgb*varying_color.rgb,surface.a);
}
