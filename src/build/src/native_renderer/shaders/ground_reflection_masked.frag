#version 450
#extension GL_GOOGLE_include_directive : require
#define GROUND_T3_CUBE
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / 738EF1214BD3A733. The retained program
// reads a base/normal/detail triplet, cube reflection, mask and two light maps.
vec3 source_normalize(vec3 v){float d=dot(v,v);return d==0.0?vec3(0.0):v*inversesqrt(d);}
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec3 detail=texture(sampler2D(t2,s2),uv01.xy*c(2).z).rgb;
    vec3 n=reconstruct_normal(texture(sampler2D(t1,s1),uv01.xy*c(2).y).rg,
        c(253).x,c(253).z,c(254).y,c(254).z,binormal_position.xyz,tangent_position.xyz);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t5,s5),uv45.xy).rgb,texture(sampler2D(t6,s6),uv45.zw).rgb,
        c(254).y,c(254).x,c(253).z,c(255).x,material,highlight);
    highlight*=detail*c(4).rgb;
    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=source_normalize(c(243).xyz-position);
    float mask=texture(sampler2D(t4,s4),uv01.zw).r*color.a;
    float facing=clamp(1.0-abs(dot(view,n)),0.0,1.0);
    vec3 environment=texture(samplerCube(t3,s3),reflect(-view,n)).rgb*c(1).rgb;
    vec3 surface=material*mix(base.rgb,environment,facing*mask)+highlight;
    finish_ground(vec4(surface,base.a));
}
