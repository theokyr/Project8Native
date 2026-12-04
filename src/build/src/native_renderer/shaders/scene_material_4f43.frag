#version 450
#extension GL_GOOGLE_include_directive : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5; layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=10) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }
// Exact 24A7/4F43 source uses c255.z for SH quadratic and c255.w for the caller mask.
vec3 scene_diffuse_lighting(vec3 n, vec3 directional_mask) {
    vec3 light = c(207).rgb + n.x * c(208).rgb;
    light += n.y * c(209).rgb + n.z * c(210).rgb;
    light += n.x * n.z * c(211).rgb;
    light += n.y * n.z * c(212).rgb;
    light += n.x * n.y * c(213).rgb;
    light += (n.z * n.z * c(255).z - c(255).y) * c(214).rgb;
    light += (n.x * n.x - n.y * n.y) * c(255).y * c(215).rgb;
    float facing = clamp(dot(n, -c(177).xyz), 0.0, 1.0);
    return light + facing * c(178).rgb * directional_mask;
}

vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);
    return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
void main() {
    // 24A7/4F43: tf3 supplies height for all three parallax-shifted UVs.
    vec3 view=safe_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));
    float height=texture(sampler2D(texture3,sampler3),r0.xy).r;
    vec2 shift=(height+c(2).x)*c(1).x*vec2(dot(view,r3.xyz)*c(255).x,
                                               dot(view,r4.xyz)*c(255).y);
    vec4 base=texture(sampler2D(texture0,sampler0),r0.xy*c(4).x+shift)*c(3);
    vec2 packed=texture(sampler2D(texture1,sampler1),r0.xy*c(4).y+shift).xy;
    vec2 xy=packed*c(254).y+c(255).x;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(254).x));
    vec3 normal=(xy.x*r3.xyz+xy.y*r4.xyz+z*r5.xyz)*inversesqrt(abs(c(255).y));
    vec3 mask=max(texture(sampler2D(texture5,sampler5),r2.zw).rgb,vec3(c(255).w));
    vec3 additive=texture(sampler2D(texture4,sampler4),r2.xy).rgb;
    vec3 lighting=(scene_diffuse_lighting(normal,mask)+additive)*color.rgb;
    float specular=0.0;
    if(dot(normal,-c(177).xyz)>0.0) {
        float facing=clamp(dot(normal,safe_normalize(view-c(177).xyz)),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(facing));
    }
    vec3 detail=texture(sampler2D(texture2,sampler2),r0.xy*c(4).z+shift).rgb;
    vec3 highlight=specular*c(178).rgb*mask*detail*c(5).rgb;
    output_color=vec4(lighting*base.rgb+highlight,base.a);
}
