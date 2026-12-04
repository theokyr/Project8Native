#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5; layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6; layout(set=0,binding=13) uniform sampler sampler6;
layout(set=0,binding=14) uniform texture2D texture7; layout(set=0,binding=15) uniform sampler sampler7;
layout(set=0,binding=16) uniform texture2D texture8; layout(set=0,binding=17) uniform sampler sampler8;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants {uvec4 bits[];} constants;
layout(location=0) in vec4 i0; layout(location=1) in vec4 i1; layout(location=2) in vec4 i2;
layout(location=3) in vec4 i3; layout(location=4) in vec4 i4; layout(location=7) in vec4 i7;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
vec4 sample_material(texture2D image,sampler state,vec2 uv) {
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
vec3 unit_direction(vec3 value) {
    float length_squared=dot(value,value);
    return length_squared>0.0?value*inversesqrt(length_squared):vec3(0.0);
}
#include "scene_diffuse_lighting.glsl"
void main() {
    vec4 base=sample_material(texture0,sampler0,i0.xy*c(2).x)*c(1);
    vec3 detail0=sample_material(texture1,sampler1,i0.xy*c(2).z).rgb;
    vec4 layer=sample_material(texture2,sampler2,i0.zw*c(5).x)*c(4);
    vec3 detail1=sample_material(texture3,sampler3,i0.zw*c(5).z).rgb;
    float layer_mask=sample_material(texture4,sampler4,i1.xy).r;
    vec4 overlay=sample_material(texture5,sampler5,i1.zw*c(8).x)*c(7);
    float overlay_mask=sample_material(texture6,sampler6,i1.zw*c(8).y).r;
    vec3 additive=sample_material(texture7,sampler7,i2.xy).rgb;
    vec3 mask=sample_material(texture8,sampler8,i2.zw).rgb;
    vec3 light=(scene_diffuse_lighting(i3.xyz,mask)+additive)*i7.rgb;
    // Preserve the interpolated normal length and both unclamped weights.
    float weight=layer.a*layer_mask*i7.a;
    vec3 detail=detail0+weight*(detail1-detail0);
    float specular=0.0;
    if(dot(i3.xyz,-c(177).xyz)>0.0) {
        vec3 view=unit_direction(c(243).xyz-i4.xyz);
        vec3 half_vector=unit_direction(view-c(177).xyz);
        float cosine=clamp(dot(half_vector,i3.xyz),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine));
    }
    vec3 highlight=specular*c(178).rgb*max(mask,vec3(c(255).z))*detail;
    vec3 primary=light*base.rgb+highlight*c(3).rgb;
    vec3 secondary=light*layer.rgb+highlight*c(6).rgb;
    vec3 surface=primary+weight*(secondary-primary);
    float overlay_weight=overlay.a*overlay_mask*i7.a;
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(surface+overlay_weight*(light*overlay.rgb-surface),base.a);
}
