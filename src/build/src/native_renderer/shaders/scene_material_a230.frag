#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t13; layout(set=0,binding=7) uniform sampler s13;
layout(set=0,binding=8) uniform texture2D t3; layout(set=0,binding=9) uniform sampler s3;
layout(set=0,binding=10) uniform texture2D t4; layout(set=0,binding=11) uniform sampler s4;
layout(set=0,binding=20,std430) readonly buffer Constants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 tangent;
layout(location=3) in vec4 bitangent; layout(location=4) in vec4 normal; layout(location=5) in vec4 world;
layout(location=8) in vec4 color; layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
void main(){vec2 enc=texture(sampler2D(t0,s0),r0.xy).rg*2.0-1.0;float nz=sqrt(max(0.0,1.0-dot(enc,enc)));
 vec3 n=normalize(tangent.xyz*enc.x+bitangent.xyz*enc.y+normal.xyz*nz);
 vec4 base=texture(sampler2D(t1,s1),r0.zw);vec3 detail=texture(sampler2D(t2,s2),r1.xy).rgb;
 vec3 authored=texture(sampler2D(t3,s3),r1.zw).rgb;float gloss=texture(sampler2D(t4,s4),r1.zw).r;
 vec3 material=texture(sampler2D(t13,s13),world.xy).zyx*c(142).x+c(142).y;
 float sky=clamp(dot(n.zxy,-c(179).zxy),0.0,1.0),sun=clamp(dot(n.zxy,-c(177).zxy),0.0,1.0);
 vec3 light=c(0).xzy+sky*c(180).xzy+sun*c(178).yxz;vec3 lit=base.rgb*detail*mix(vec3(1),authored,0.35)*light*material*color.rgb;
 output_color=vec4(lit+authored*gloss*c(2).rgb,base.a*color.a);}
