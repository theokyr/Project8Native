#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family D8A7C6C9422B5728 / CA7AD8EAB515B691.
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec4 second=texture(sampler2D(t3,s3),uv01.zw*c(5).x)*c(4);
    float weight=second.a*texture(sampler2D(t6,s6),uv23.xy).r*color.a;
    vec3 n0=reconstruct_normal(texture(sampler2D(t1,s1),uv01.xy*c(2).y).rg,
        c(254).z,c(255).w,c(255).x,c(254).x,binormal_position.xyz,tangent_position.xyz);
    vec3 n1=reconstruct_normal(texture(sampler2D(t4,s4),uv01.zw*c(5).y).rg,
        c(254).z,c(255).w,c(255).x,c(254).x,second_binormal,second_tangent);
    vec3 n=mix(n0,n1,weight);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t7,s7),uv23.zw).rgb,texture(sampler2D(t8,s8),uv45.xy).rgb,
        c(255).x,c(255).y,c(254).y,c(254).w,material,highlight);
    vec3 detail=mix(texture(sampler2D(t2,s2),uv01.xy*c(2).z).rgb,
                    texture(sampler2D(t5,s5),uv01.zw*c(5).z).rgb,weight);
    highlight*=detail;
    vec3 primary=material*base.rgb+highlight*c(3).rgb;
    vec3 secondary=material*second.rgb+highlight*c(6).rgb;
    finish_ground(vec4(mix(primary,secondary,weight),base.a));
}
