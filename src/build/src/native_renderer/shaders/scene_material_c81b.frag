#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3;layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4;layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5;layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(push_constant) uniform MaterialRaster{
    vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;
    uint alpha_enabled;uint alpha_compare;float alpha_reference;
} raster;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6;layout(location=7) in vec4 r7;layout(location=10) in vec4 r10;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
vec3 source_normalize(vec3 v) {
    float squared_length=dot(v,v);
    return squared_length==0.0?vec3(0.0):v*inversesqrt(squared_length);
}
void main() {
    vec4 base=texture(sampler2D(texture0,sampler0),r0.zw*c(2).x)*c(1);
    vec2 xy=texture(sampler2D(texture1,sampler1),r0.zw*c(2).y).xy;
    xy=xy*c(254).x+c(254).y;
    float z=sqrt(abs(c(255).y-dot(xy,xy)+c(255).w));
    vec3 normal=inversesqrt(abs(c(255).y))*(xy.x*r7.xyz+xy.y*r6.xyz+z*r5.xyz);
    vec3 detail=texture(sampler2D(texture2,sampler2),r0.zw*c(2).z).rgb;
    // The guest multiplies the alpha export by this scalar after the normal
    // reconstruction, so it also controls the alpha-test coverage.
    float alpha_mask=texture(sampler2D(texture3,sampler3),r1.xy).r;
    float alpha=base.a*alpha_mask*r10.a;
    vec3 additive=texture(sampler2D(texture4,sampler4),r2.xy).rgb;
    vec3 mask=max(texture(sampler2D(texture5,sampler5),r2.zw).rgb,vec3(c(255).z));
    vec3 light=scene_diffuse_lighting(normal,mask)+additive;
    float specular=0.0;
    if(dot(normal,-c(177).xyz)>0.0) {
        vec3 view=source_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));
        float facing=clamp(dot(normal,source_normalize(view-c(177).xyz)),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));
    }
    vec3 highlight=specular*c(178).rgb*mask*detail*c(3).rgb;
    if(raster.alpha_enabled!=0u && !(alpha>raster.alpha_reference)) discard;
    output_color=vec4(base.rgb*light*r10.rgb+highlight,alpha);
}
