#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=10) in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MaterialPush {
    uvec4 c0; uvec4 c1; uvec4 c3; uvec4 c4; uvec4 c142;
    uint alpha_enabled; uint alpha_compare; float alpha_reference;
} raster;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }
void main() {
    vec4 t0=r0, t1=r1, t2=vec4(0.0), t3=r3, t4=r4, t5=r5, t6=vec4(0.0), t10=color;
    t1=r0.xyxy*c(1).zzyy;
    t10.xy=r0.xy*c(1).x;
    t0.z=texture(sampler2D(texture0,sampler0),t10.xy).a;
    t10.x=texture(sampler2D(texture2,sampler2),t1.xy).r;
    t0.xy=texture(sampler2D(texture1,sampler1),t1.zw).rg;
    t2.y=-t5.w+c(243).z;
    t10.x-=c(255).x;
    t10.y=t0.y;
    t10.x*=c(5).x;
    t10.z=t0.x;
    t6.x=t10.x+c(255).x; t6.z=t10.z+c(255).y; t6.w=t10.y+c(255).y;
    t6.y=dot(t6.zw,t6.zw)+c(255).z;
    t0.xy=c(255).xx-t6.xy;
    float previous=-t4.w;
    t10.x=t0.y+t6.y;
    t2.z=c(243).y+previous;
    t2.w=-t3.w+c(243).x;
    t2.x=inversesqrt(abs(t10.x));
    t10.z=dot(t2.ywz,t2.ywz);
    t1.x=sqrt(abs(t0.y));
    t10.xy=t6.wz*t2.x;
    t1.y=inversesqrt(abs(t10.z));
    t2*=t1.xyyy;
    t10.z=t2.x-c(255).x;
    t10.xyz=t10.yzx*c(2).x;
    t1.xyz=t10.z*t4.zyx;
    t0.w=c(255).x+t10.y;
    t1.xyz=t10.x*t3.xzy+t1.zxy;
    t1.xyz=t0.w*t5.xzy+t1.xyz;
    t10.y=dot(t2.ywz,t1.yxz);
    t0.w=t0.z*c(0).w;
    t10.y=log2(abs(t10.y));
    t0.z=c(4).x*t10.y;
    t10.y=t0.w*t10.w;
    t10.x=exp2(t0.z);
    t10.x=clamp(-t10.x*c(3).x+c(255).x,0.0,1.0);
    t10.x+=t0.x;
    float alpha=t10.y*t10.x;
    if(raster.alpha_enabled!=0u && !(alpha>raster.alpha_reference)) discard;
    output_color=vec4(0.0,0.0,0.0,alpha);
}
