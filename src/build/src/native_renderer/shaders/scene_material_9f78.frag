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
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6; layout(location=7) in vec4 r7; layout(location=10) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }
#include "scene_diffuse_lighting.glsl"
vec3 normal_sample(vec2 sample_xy,vec3 binormal,vec3 tangent) {
    vec2 xy=sample_xy*c(254).y+c(255).w;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(254).x));
    return (xy.x*binormal+xy.y*tangent+z*r5.xyz)*inversesqrt(abs(c(255).y));
}
vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);
    return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
float directional_highlight(vec3 normal,vec3 view,vec3 light) {
    if(dot(normal,-light)<=0.0)return 0.0;
    float facing=clamp(dot(normal,safe_normalize(view-light)),0.0,1.0);
    return c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));
}
vec4 sample_material(texture2D image, sampler state, vec2 uv) {
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
void main() {
    vec4 base=sample_material(texture0,sampler0,r0.xy*c(2).x)*c(1);
    vec4 first=sample_material(texture3,sampler3,r0.zw*c(5).x)*c(4);
    float w1=first.a*sample_material(texture6,sampler6,r1.xy).r*color.a;
    vec3 n=normal_sample(sample_material(texture1,sampler1,r0.xy*c(2).y).xy,r3.xyz,r4.xyz);
    vec3 n1=normal_sample(sample_material(texture4,sampler4,r0.zw*c(5).y).xy,r6.xyz,r7.xyz);
    n+=w1*(n1-n);
    vec3 mask=sample_material(texture8,sampler8,r2.zw).rgb;
    vec3 additive=sample_material(texture7,sampler7,r2.xy).rgb;
    vec3 material=(scene_diffuse_lighting(n,mask)+additive)*color.rgb;
    vec3 view=safe_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));
    float first_specular=directional_highlight(n,view,c(177).xyz);
    float second_specular=directional_highlight(n,view,c(179).xyz);
    vec3 detail=sample_material(texture2,sampler2,r0.xy*c(2).z).rgb;
    detail+=w1*(sample_material(texture5,sampler5,r0.zw*c(5).z).rgb-detail);
    // The second directional term shares the blended normal and detail map.
    vec3 highlight=(first_specular*c(178).rgb+second_specular*c(180).rgb)*max(mask,vec3(c(254).y))*detail;
    vec3 primary=material*base.rgb+highlight*c(3).rgb;
    vec3 secondary=material*first.rgb+highlight*c(6).rgb;
    // Source layer weights permit extrapolation and preserve base alpha.
    vec3 surface=primary+w1*(secondary-primary);
    output_color=vec4(surface,base.a);
}
