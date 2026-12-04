#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=6) uniform texture2D texture13; layout(set=0,binding=7) uniform sampler sampler13;
layout(set=0,binding=20,std430) readonly buffer Constants {uvec4 bits[];} constants;
layout(location=0) in vec4 r0; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5; layout(location=8) in vec4 r8;
layout(location=0) out vec4 output_color; vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
void main(){vec3 t13=texture(sampler2D(texture13,sampler13),r5.xy).rgb;vec4 t0=texture(sampler2D(texture0,sampler0),r0.zw);
 vec3 material=t13.zyx*c(142).x+c(142).y;vec3 n=normalize(r4.xyz);
 float sky=clamp(dot(n.zxy,-c(179).zxy),0,1),sun=clamp(dot(n.zxy,-c(177).zxy),0,1);
 vec3 light=sky*c(180).xzy+c(0).xzy+(sun*c(178).xyz).yxz*t13.yxz;
 vec3 value=(light.zxy*r8.zyx).zxy*c(1).xzy;vec4 q=vec4(value,t0.a);
 q.yzw=value.zxy*t0.yyx;output_color=vec4(q.zyw*material.zyx,c(1).w*t0.a);}
