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
layout(set=0,binding=18) uniform texture2D texture9; layout(set=0,binding=19) uniform sampler sampler9;
layout(set=0,binding=20) uniform texture2D texture10; layout(set=0,binding=21) uniform sampler sampler10;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6; layout(location=7) in vec4 r7; layout(location=10) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }
// Source family 24A752FF1236C93E / 318B598C9CCBAA80.
// This eleven-asset variant omits ambient SH and adds a second specular light.
vec3 normal_sample(vec2 sample_xy,vec3 binormal,vec3 tangent) {
    vec2 xy=sample_xy*c(255).x+c(254).z;
    float z=sqrt(abs(c(254).w-dot(xy,xy)-c(254).x));
    return (xy.x*binormal+xy.y*tangent+z*r5.xyz)*inversesqrt(abs(c(254).w));
}
vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);
    return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
void main() {
    vec4 base=texture(sampler2D(texture0,sampler0),r0.xy*c(2).x)*c(1);
    vec4 first=texture(sampler2D(texture3,sampler3),r0.zw*c(5).x)*c(4);
    vec4 second=texture(sampler2D(texture7,sampler7),r1.zw*c(8).x)*c(7);
    float w1=first.a*texture(sampler2D(texture6,sampler6),r1.xy).r*color.a;
    float w2=second.a*texture(sampler2D(texture8,sampler8),r1.zw*c(8).y).r*color.a;
    vec3 n=normal_sample(texture(sampler2D(texture1,sampler1),r0.xy*c(2).y).xy,r3.xyz,r4.xyz);
    vec3 n1=normal_sample(texture(sampler2D(texture4,sampler4),r0.zw*c(5).y).xy,r6.xyz,r7.xyz);
    n+=w1*(n1-n);n+=w2*(r5.xyz-n);
    vec3 mask=max(texture(sampler2D(texture10,sampler10),r2.zw).rgb,vec3(c(254).y));
    vec3 additive=texture(sampler2D(texture9,sampler9),r2.xy).rgb;
    vec3 material=additive*mask*color.rgb;
    vec3 view=safe_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));
    float primary_specular=0.0,secondary_specular=0.0;
    if(dot(n,-c(177).xyz)>0.0) {
        float facing=clamp(dot(n,safe_normalize(view-c(177).xyz)),0.0,1.0);
        primary_specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));
    }
    if(dot(n,-c(179).xyz)>0.0) {
        float facing=clamp(dot(n,safe_normalize(view-c(179).xyz)),0.0,1.0);
        secondary_specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));
    }
    vec3 detail=texture(sampler2D(texture2,sampler2),r0.xy*c(2).z).rgb;
    detail+=w1*(texture(sampler2D(texture5,sampler5),r0.zw*c(5).z).rgb-detail);
    vec3 highlight=(primary_specular*c(178).rgb+secondary_specular*c(180).rgb)*mask*detail;
    vec3 primary=material*base.rgb+highlight*c(3).rgb;
    vec3 secondary=material*first.rgb+highlight*c(6).rgb;
    // Source layer weights permit extrapolation and preserve base alpha.
    vec3 surface=primary+w1*(secondary-primary);
    surface+=w2*(material*second.rgb-surface);
    output_color=vec4(surface,base.a);
}
