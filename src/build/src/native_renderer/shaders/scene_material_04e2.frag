#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3; layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4; layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5; layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=12) uniform texture2D t6; layout(set=0,binding=13) uniform sampler s6;
layout(set=0,binding=14) uniform texture2D t7; layout(set=0,binding=15) uniform sampler s7;
layout(set=0,binding=16) uniform texture2D t8; layout(set=0,binding=17) uniform sampler s8;
layout(set=0,binding=18) uniform texture2D shadow0; layout(set=0,binding=20) uniform texture2D shadow1;
layout(set=0,binding=32,std430) readonly buffer PixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=4) in vec3 normal; layout(location=5) in vec3 world;
layout(location=6) in vec3 projected0; layout(location=7) in vec3 projected1; layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster{uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
float depth(texture2D target,vec3 p){ivec2 q=clamp(ivec2(p.xy*vec2(textureSize(target,0))),ivec2(0),textureSize(target,0)-1);return texelFetch(target,q,0).r;}
void main(){
 vec4 base=texture(sampler2D(t0,s0),r0.xy*c(2).x)*c(1);
 vec4 l1=texture(sampler2D(t3,s3),r0.zw*c(5).x)*c(4);
 vec4 l2=texture(sampler2D(t5,s5),r1.zw*c(8).x)*c(7);
 float w1=texture(sampler2D(t4,s4),r1.xy).r*l1.a*color.a;
 float w2=texture(sampler2D(t6,s6),r2.xy).r*l2.a*color.a;
 vec3 surface=mix(mix(base.rgb,l1.rgb,w1),l2.rgb,w2);
 vec3 n=normal; vec3 light=c(207).rgb+n.x*c(208).rgb+n.y*c(209).rgb+n.z*c(210).rgb;
 float visible=min(float(projected0.z<=depth(shadow0,projected0))+float(projected1.z<=depth(shadow1,projected1)),1.0);
 vec3 additive=texture(sampler2D(t7,s7),r2.xy).rgb;
 vec3 mask=max(texture(sampler2D(t8,s8),r2.zw).rgb,vec3(c(254).x));
 vec3 detail=texture(sampler2D(t2,s2),r0.xy*c(2).z).rgb*c(3).rgb;
 if(raster.alpha_enabled!=0u&&!(base.a>raster.alpha_reference))discard;
 output_color=vec4(surface*(light+additive)*color.rgb+detail*mask*visible,base.a);
}
