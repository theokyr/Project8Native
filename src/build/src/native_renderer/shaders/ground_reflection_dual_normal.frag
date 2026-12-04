#version 450
#extension GL_GOOGLE_include_directive : require
#define GROUND_T3_CUBE
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / 51A47B7B5590D315. Fetches 0--2 and
// 4--6 are the two surface triplets, fetch 7 supplies their blend weight,
// and fetches 8/9 are the common ground light maps.
vec3 source_normalize(vec3 v){float d=dot(v,v);return d==0.0?vec3(0.0):v*inversesqrt(d);}
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec4 second=texture(sampler2D(t4,s4),uv01.zw*c(9).x)*c(8);
    float weight=texture(sampler2D(t7,s7),uv23.xy).r*second.a*color.a;
    vec3 n0=reconstruct_normal(texture(sampler2D(t1,s1),uv01.xy*c(2).y).rg,
        c(253).w,c(253).y,c(254).x,c(254).w,binormal_position.xyz,tangent_position.xyz);
    vec3 n1=reconstruct_normal(texture(sampler2D(t5,s5),uv01.zw*c(9).y).rg,
        c(253).w,c(253).y,c(254).x,c(254).w,second_binormal,second_tangent);
    vec3 n=mix(n0,n1,weight);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t8,s8),uv45.xy).rgb,texture(sampler2D(t9,s9),uv45.zw).rgb,
        c(254).x,c(254).y,c(253).z,c(253).x,material,highlight);
    vec3 detail=mix(texture(sampler2D(t2,s2),uv01.xy*c(2).z).rgb,
                    texture(sampler2D(t6,s6),uv01.zw*c(9).z).rgb,weight);
    highlight*=detail;
    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=source_normalize(c(243).xyz-position);
    float fresnel=clamp(1.0-abs(dot(view,n)),0.0,1.0);
    vec3 environment=texture(samplerCube(t3,s3),reflect(-view,n)).rgb*c(1).rgb;
    vec3 albedo=mix(base.rgb,second.rgb,weight);
    finish_ground(vec4(material*mix(albedo,environment,fresnel*c(5).x)+highlight,base.a));
}
