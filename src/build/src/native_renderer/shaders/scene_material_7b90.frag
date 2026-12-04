#version 450
#extension GL_GOOGLE_include_directive : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5; layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6; layout(set=0,binding=13) uniform sampler sampler6;
layout(set=0,binding=14) uniform texture2D texture7; layout(set=0,binding=15) uniform sampler sampler7;
layout(set=0,binding=16) uniform texture2D texture8; layout(set=0,binding=17) uniform sampler sampler8;
layout(set=0,binding=18) uniform texture2D texture9; layout(set=0,binding=19) uniform sampler sampler9;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6; layout(location=7) in vec4 r7;
layout(location=10) centroid in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }
#include "scene_diffuse_lighting.glsl"
vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);
    return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
vec3 normal_sample(vec2 packed,vec3 binormal,vec3 tangent) {
    vec2 xy=packed*c(255).w+c(255).z;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(254).x));
    return (xy.x*binormal+xy.y*tangent+z*r5.xyz)*inversesqrt(abs(c(255).y));
}
void main() {
    // 24A7/7B90 blends two 2D material layers after a base-layer parallax shift.
    vec3 view=safe_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));
    // Source fetch3 writes its red component into the scalar height register.
    float height=texture(sampler2D(texture3,sampler3),r0.xy).r;
    vec2 shift=(height+c(2).x)*c(1).x*vec2(dot(view,r3.xyz)*c(255).z,
                                               dot(view,r4.xyz)*c(255).y);
    vec4 base=texture(sampler2D(texture0,sampler0),r0.xy*c(4).x+shift)*c(3);
    vec4 layer=texture(sampler2D(texture4,sampler4),r0.zw*c(7).x)*c(6);
    float weight=layer.a*texture(sampler2D(texture7,sampler7),r1.xy).r*color.a;
    vec3 first_normal=normal_sample(texture(sampler2D(texture1,sampler1),r0.xy*c(4).y+shift).xy,
                                    r3.xyz,r4.xyz);
    vec3 second_normal=normal_sample(texture(sampler2D(texture5,sampler5),r0.zw*c(7).y).xy,
                                     r6.xyz,r7.xyz);
    vec3 normal=first_normal+weight*(second_normal-first_normal);
    vec3 detail=texture(sampler2D(texture2,sampler2),r0.xy*c(4).z+shift).rgb;
    detail+=weight*(texture(sampler2D(texture6,sampler6),r0.zw*c(7).z).rgb-detail);
    vec3 mask=max(texture(sampler2D(texture9,sampler9),r2.zw).rgb,vec3(c(254).y));
    vec3 additive=texture(sampler2D(texture8,sampler8),r2.xy).rgb;
    vec3 lighting=(scene_diffuse_lighting(normal,mask)+additive)*color.rgb;
    float specular=0.0;
    if(dot(normal,-c(177).xyz)>0.0) {
        float facing=clamp(dot(normal,safe_normalize(view-c(177).xyz)),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));
    }
    vec3 highlight=specular*c(178).rgb*mask*detail;
    vec3 primary=lighting*base.rgb+highlight*c(5).rgb;
    vec3 secondary=lighting*layer.rgb+highlight*c(8).rgb;
    output_color=vec4(primary+weight*(secondary-primary),base.a);
}
