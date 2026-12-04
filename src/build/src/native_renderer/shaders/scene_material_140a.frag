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
layout(set=0,binding=16) uniform texture2D t8;layout(set=0,binding=17) uniform sampler s8;
layout(set=0,binding=18) uniform texture2D t9;layout(set=0,binding=19) uniform sampler s9;
layout(set=0,binding=20) uniform texture2D t10;layout(set=0,binding=21) uniform sampler s10;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;
layout(location=8) in vec4 color;layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
vec3 safe_normalize(vec3 v){float q=dot(v,v);return q==0.0?vec3(0.0):v*inversesqrt(q);}
vec3 normal_sample(vec2 xy){xy=xy*c(254).w+c(255).w;float z=sqrt(abs(c(254).z-dot(xy,xy)));return safe_normalize(xy.x*r3.xyz+xy.y*r4.xyz+z*r5.xyz);}
void main(){
    vec4 base=texture(sampler2D(t0,s0),r0.xy*c(2).x)*c(1);
    vec3 normal=normal_sample(texture(sampler2D(t1,s1),r0.xy*c(2).y).xy);
    vec3 detail=texture(sampler2D(t2,s2),r0.xy*c(2).z).rgb;
    vec4 layer1=texture(sampler2D(t3,s3),r0.zw*c(5).x)*c(4);
    float w1=texture(sampler2D(t4,s4),r0.zw*c(5).y).r;
    vec4 layer2=texture(sampler2D(t5,s5),r1.xy*c(7).x)*c(6);
    float w2=texture(sampler2D(t6,s6),r1.xy*c(7).y).r;
    vec4 layer3=texture(sampler2D(t7,s7),r1.zw*c(9).x)*c(8);
    float w3=texture(sampler2D(t8,s8),r1.zw*c(9).y).r;
    vec4 surface=mix(base,layer1,w1);surface=mix(surface,layer2,w2);surface=mix(surface,layer3,w3);
    vec3 additive=texture(sampler2D(t9,s9),r2.xy).rgb;
    vec3 mask=max(texture(sampler2D(t10,s10),r2.zw).rgb,vec3(c(254).x));
    vec3 light=(scene_diffuse_lighting(normal,mask)+additive)*color.rgb;
    float specular=0.0;if(dot(normal,-c(177).xyz)>0.0){vec3 view=safe_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));float facing=clamp(dot(normal,safe_normalize(view-c(177).xyz)),0.0,1.0);specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));}
    vec3 highlight=specular*c(178).rgb*mask*detail*c(3).rgb;
    output_color=vec4(surface.rgb*light+highlight,surface.a*color.a);
}
