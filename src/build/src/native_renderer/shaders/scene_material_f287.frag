#version 450
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3;layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4;layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;
layout(location=8) in vec4 r8;layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
void main(){
 vec2 normal_xy=texture(sampler2D(texture0,sampler0),r0.xy).xy*c(254).x+c(254).y;
 float normal_z=sqrt(abs(c(255).y-(dot(normal_xy,normal_xy)+c(255).w)));
 vec3 n=normal_xy.y*r4.yxz+normal_xy.x*r3.yxz+normal_z*r5.yxz;
 vec3 camera=vec3(c(243).x-r3.w,c(243).y-r4.w,c(243).z-r5.w);
 vec3 view=camera*inversesqrt(dot(camera,camera));
 vec3 half_delta=view-c(177).xyz;
 vec3 half_n=half_delta*inversesqrt(dot(half_delta,half_delta));
 float diffuse_raw=dot(n.zyx,-c(177).zxy);
 float diffuse=clamp(diffuse_raw,0.0,1.0);
 float spec=diffuse_raw>0.0?pow(clamp(dot(half_n.zxy,n.zyx),0.0,1.0),c(2).x):0.0;
 vec3 mask=max(texture(sampler2D(texture4,sampler4),r2.xy).zxy,vec3(c(255).z));
 vec3 l=c(207).zxy+n.y*c(208).zxy;
 l=n.x*c(209).yzx+l.zxy;
 l=n.z*c(210).xyz+l.zxy;
 l=n.y*n.z*c(211).zxy+l.zxy;
 l=n.x*n.z*c(212).yzx+l.zxy;
 l=n.x*n.y*c(213).xyz+l.zxy;
 l=(n.z*n.z*c(255).x-c(255).y)*c(214).zxy+l.zxy;
 l=(n.y*n.y-n.x*n.x)*c(215).yzx+l.zxy;
 l=diffuse*c(178).yxz*mask.zyx+l.xzy;
 vec3 tex3=texture(sampler2D(texture3,sampler3),r1.zw).yxz;
 vec3 lit=(l+tex3)*r8.yxz;
 vec3 highlight=spec*c(178).xyz;
 highlight=highlight.zxy*mask;
 highlight=highlight.yxz*texture(sampler2D(texture2,sampler2),r1.xy).xzy;
 highlight=highlight.xzy*c(1).xyz;
 vec4 base=texture(sampler2D(texture1,sampler1),r0.zw).yxzw*c(0).yxzw;
 output_color=vec4((lit*base.xyz+highlight.yxz).yxz,base.w);
}
