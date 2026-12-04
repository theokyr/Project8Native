#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4;layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5;layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=12) uniform texture2D t6;layout(set=0,binding=13) uniform sampler s6;
layout(set=0,binding=14) uniform texture2D t7;layout(set=0,binding=15) uniform sampler s7;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;
layout(location=2) in vec4 r2;layout(location=3) in vec4 r3;
layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6;layout(location=7) in vec4 r7;
layout(location=10) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
vec3 normalize_source(vec3 value){
 float length_squared=dot(value,value);
 return length_squared==0.0?vec3(0.0):value*inversesqrt(abs(length_squared));
}
void main(){
 vec4 base=texture(sampler2D(t0,s0),r0.zw*c(2).x)*c(1);
 vec2 normal_xy=texture(sampler2D(t1,s1),r0.zw*c(2).y).xy*c(254).x+c(255).w;
 float normal_z=sqrt(abs(c(255).y-dot(normal_xy,normal_xy)-c(254).y));
 vec3 detail=texture(sampler2D(t2,s2),r0.zw*c(2).z).rgb;
 float layer_weight=texture(sampler2D(t3,s3),r1.xy).r;
 vec4 second=texture(sampler2D(t4,s4),r1.zw*c(5).x);
 float normal_weight=texture(sampler2D(t5,s5),r1.zw*c(5).y).r;
 vec3 additive=texture(sampler2D(t6,s6),r2.xy).rgb;
 vec3 mask=max(texture(sampler2D(t7,s7),r2.zw).rgb,vec3(c(255).z));
 vec3 normal=normalize_source(normal_xy.x*r3.xyz+normal_xy.y*r6.xyz+normal_z*r5.xyz);
 normal=normalize_source(mix(normal,r7.xyz,clamp(normal_weight,0.0,1.0)));
 vec3 lighting=(scene_diffuse_lighting(normal,mask)+additive)*color.rgb;
 vec3 view=normalize_source(c(243).xyz-vec3(r3.w,r4.w,r5.w));
 vec3 half_direction=normalize_source(view-c(177).xyz);
 float cosine=clamp(dot(normal,half_direction),0.0,1.0);
 float highlight=dot(normal,-c(177).xyz)>0.0?
     (c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine))):0.0;
 vec3 specular=highlight*c(178).rgb*mask*detail*c(3).rgb;
 // The source blends two lit layers; exact register-lane parity remains open.
 vec3 surface=mix(lighting*base.rgb+specular,
                  lighting*second.rgb*c(4).rgb+specular,layer_weight);
 output_color=vec4(surface,base.a);
}
