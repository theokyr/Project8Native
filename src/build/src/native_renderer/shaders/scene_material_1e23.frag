#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform textureCube texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 in_r0; layout(location=1) in vec4 in_r1;
layout(location=2) in vec4 in_r2; layout(location=3) in vec4 in_r3;
layout(location=4) in vec4 in_r4; layout(location=5) in vec4 in_r5;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
const float fetch_rounding=1.5/1024.0;
vec4 sample0(vec2 uv){return texture(sampler2D(texture0,sampler0),uv+vec2(fetch_rounding)/vec2(textureSize(texture0,0)));}
vec4 sample1(vec2 uv){return texture(sampler2D(texture1,sampler1),uv+vec2(fetch_rounding)/vec2(textureSize(texture1,0)));}
vec4 sample2(vec2 uv){return texture(sampler2D(texture2,sampler2),uv+vec2(fetch_rounding)/vec2(textureSize(texture2,0)));}
vec3 safe_normalize(vec3 v){float d=dot(v,v);return d==0.0?vec3(0.0):v*inversesqrt(d);}
float source_power(float x,float e){return e==0.0?1.0:exp2(e*log2(x));}
vec3 cube_direction(vec3 direction,float center) {
    vec3 a=abs(direction);vec2 st;float major;int face;
    if(a.z>=a.x&&a.z>=a.y){major=a.z;face=direction.z<0.0?5:4;st=vec2(direction.z<0.0?-direction.x:direction.x,-direction.y);}
    else if(a.y>=a.x){major=a.y;face=direction.y<0.0?3:2;st=vec2(direction.x,direction.y<0.0?-direction.z:direction.z);}
    else {major=a.x;face=direction.x<0.0?1:0;st=vec2(direction.x<0.0?direction.z:-direction.z,-direction.y);}
    st=major==0.0?vec2(0.0):st/(2.0*major);
    st=2.0*(st+center+vec2(fetch_rounding)/vec2(textureSize(texture3,0)))-3.0;
    if(face==0)return vec3(1.0,-st.y,-st.x);if(face==1)return vec3(-1.0,-st.y,st.x);
    if(face==2)return vec3(st.x,1.0,st.y);if(face==3)return vec3(st.x,-1.0,-st.y);
    if(face==4)return vec3(st.x,-st.y,1.0);return vec3(-st.x,-st.y,-1.0);
}
void main(){
    vec4 r0=in_r0,r1=in_r1,r2=in_r2,r3=in_r3,r4=in_r4,r5=in_r5;
    vec4 r6=vec4(0.0),r7=vec4(0.0),r8=vec4(0.0),r9=vec4(0.0),r10=vec4(0.0);
    r7.xyz=sample2(r0.zw).xzy;
    r6.xy=c(9).xy*c(155).x;r6.zw=c(6).xy*c(155).x;
    float reciprocal_w=1.0/r1.w;
    r7.xyz=r7.xzy*c(255).y+c(255).x;
    r5.xy=reciprocal_w*r1.xy;
    vec2 projected=r5.xy*c(254).x+c(254).x;r5.x=projected.x;r5.z=projected.y;
    r1=r7.yxzx*c(10).x+r6.xywz;
    r0=r1+r0.xyyx;r5.y=c(255).w-r5.z;
    r8.xy=sample0(r0.wz).xy;r8.zw=sample1(r0.xy).xy;
    // TF12 is the captured null projected descriptor, hence vec4(0).
    r0=vec4(0.0);
    r7.xyz=c(3).xyz-c(2).xyz;
    r6.xyz=c(243).xyz-vec3(r2.w,r3.w,r4.w);
    float l2=dot(r2.zxy,r2.zxy),l3=dot(r3.zxy,r3.zxy),l4=dot(r4.zxy,r4.zxy);
    r1.xyz=r4.xyz*inversesqrt(abs(l4));r0.xyz=r3.xyz*inversesqrt(abs(l3));
    float view_l2=dot(r6.zxy,r6.zxy);r10=r0*c(7).x;
    r9=r8.zwxy*c(255).y+c(255).x;
    vec2 packed_len=vec2(dot(r9.xy,r9.xy),dot(r9.zw,r9.zw))+c(255).z;
    vec2 packed_z=c(255).w-packed_len;
    r3.zw=packed_len.yx+packed_z.yx;
    r3.xy=r10.xy-r10.zw;
    vec2 inv_len=inversesqrt(abs(r3.wz));
    r4.yz=r9.yx*inv_len.x;r3.zw=r9.wz*inv_len.y;
    r5.xy=inv_len*sqrt(abs(packed_z));
    r9.xy=vec2(dot(r3.zy,c(254).xx),dot(r3.wx,c(254).xx))+c(255).z;
    r4.w=r5.x-c(255).w;r4.x=r2.x*r5.x;
    r10.yzw=r4.zzy*c(8).x;r10.x=c(254).x*r5.y;
    r9.zw=r10.xw+c(255).xy;
    r8.xyz=r9.xyz*c(5).x;r4.zw=r8.yx+r10.yz;
    r3.xy=r4.wz+r3.yx;r3.z+=r8.z;
    r6.xyz=safe_normalize(r6.zyx);r3.xyz=safe_normalize(r3.yxz);
    r0.xyz=r3.y*r0.zxy;r0.xyz=r3.x*r4.yzx+r0.zxy;r4.xyz=r3.z*r1.zyx+r0.yxz;
    float ndv=dot(-r6.xzy,r4.xzy);r5.y=dot(r6.xzy,r4.xzy);
    r5.z=c(255).w-ndv*ndv;r0.x=ndv+ndv;
    r0.xzw=-r0.x*r4.zyx-r6.zyx;
    r5.z=c(255).w-c(14).x*r5.z;
    float cube_enable=r5.z>=0.0?1.0:0.0;r5.z*=cube_enable;
    r7.w=cube_enable*c(14).x;
    vec3 cube0=texture(samplerCube(texture3,sampler3),cube_direction(r0.xzw,c(254).y)).rgb;
    r2=r7*clamp(r5.y,0.0,1.0);
    r5.z=r2.w+sqrt(abs(r5.z));r0.xyz=r5.z*r4.xzy;
    r0.xyz=r7.w*(-r6.zyx)-r0.yzx;
    vec3 cube1=texture(samplerCube(texture3,sampler3),cube_direction(r0.zxy,c(254).y)).rgb;
    float blend=source_power(abs(r5.y),c(13).x);
    blend=c(255).w-blend*c(12).x;
    r7.xyz=mix(cube1.xzy,cube0.xzy,blend);
    r2.xyz=r2.zyx+c(2).zyx;
    r0=vec4(0.0);
    // The captured loop word is count=2,start=0,step=0. The body advances
    // r0.x itself, selecting the first and second authored light records.
    for(int light=0;light<2;++light){
        vec3 light_color=light==0?c(178).zyx:c(180).zyx;
        vec3 light_vector=light==0?-c(177).zyx:-c(179).zyx;
        vec3 half_vector=safe_normalize(r6.xyz+light_vector);
        float facing=dot(r4.xzy,light_vector.xzy);
        float specular=0.0;
        if(facing>0.0)specular=source_power(clamp(dot(half_vector.xzy,r4.xzy),0.0,1.0),c(0).x);
        r0.yzw+=light_color*specular;r0.x+=c(255).w;
    }
    float alpha=c(1).x*r5.z*r5.w;
    vec3 combined=r0.yzw*c(4).zyx+r2.xyz;
    vec3 difference=-combined.zxy+r7.xyz;
    output_color=vec4(difference.xzy*c(11).x+combined.zyx,alpha);
}
