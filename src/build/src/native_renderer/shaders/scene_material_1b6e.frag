#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3;layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4;layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5;layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6;layout(set=0,binding=13) uniform sampler sampler6;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;
layout(location=5) in vec4 r5;layout(location=8) in vec4 r8;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
vec3 source_normalize(vec3 value){
    float squared=dot(value,value);
    return squared==0.0?vec3(0.0):value*inversesqrt(squared);
}
void main(){
    // This seven-fetch program uses a normal map and two specular lights,
    // without the spherical-harmonic polynomial in the older 4A2F variants.
    vec4 base=texture(sampler2D(texture0,sampler0),r0.xy*c(2).x)*c(1);
    vec2 tangent_xy=texture(sampler2D(texture1,sampler1),r0.xy*c(2).y).xy;
    tangent_xy=tangent_xy*c(254).x+c(254).z;
    float tangent_z=sqrt(abs(c(254).w-dot(tangent_xy,tangent_xy)-c(255).x));
    vec3 normal=inversesqrt(abs(c(254).w))*(
        tangent_xy.x*r4.xyz+tangent_xy.y*r3.xyz+tangent_z*r5.xyz);
    vec3 detail=texture(sampler2D(texture2,sampler2),r0.xy*c(2).z).rgb;
    vec4 layer=texture(sampler2D(texture3,sampler3),r0.zw*c(5).x);
    float layer_mask=texture(sampler2D(texture4,sampler4),r0.zw*c(5).y).r;
    vec3 additive=texture(sampler2D(texture5,sampler5),r2.xy).rgb;
    vec3 mask=max(texture(sampler2D(texture6,sampler6),r2.zw).rgb,vec3(c(254).y));
    float weight=layer.a*c(4).w*layer_mask*r8.a;
    vec3 surface=base.rgb+weight*(layer.rgb*c(4).rgb-base.rgb);

    vec3 position=vec3(r3.w,r4.w,r5.w);
    vec3 view=source_normalize(c(243).xyz-position);
    vec3 highlight=vec3(0.0);
    if(dot(normal,-c(177).xyz)>0.0){
        float facing=clamp(dot(normal,source_normalize(view-c(177).xyz)),0.0,1.0);
        highlight+=(c(0).x==0.0?1.0:exp2(c(0).x*log2(facing)))*c(178).rgb;
    }
    if(dot(normal,-c(179).xyz)>0.0){
        float facing=clamp(dot(normal,source_normalize(view-c(179).xyz)),0.0,1.0);
        highlight+=(c(0).x==0.0?1.0:exp2(c(0).x*log2(facing)))*c(180).rgb;
    }
    vec3 diffuse=surface*(2.0*additive*mask*r8.rgb);
    output_color=vec4(diffuse+highlight*mask*detail*c(3).rgb,base.a);
}
