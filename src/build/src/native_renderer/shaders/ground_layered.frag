#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 5F660D40B7EA01EC / 0A1886B0ECF24E9F.
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec4 second=texture(sampler2D(t3,s3),uv01.zw*c(5).x)*c(4);
    vec4 overlay=texture(sampler2D(t5,s5),uv23.xy*c(7).x)*c(6);
    float first_weight=second.a*texture(sampler2D(t4,s4),uv01.zw*c(5).y).r*color.a;
    float second_weight=overlay.a*texture(sampler2D(t6,s6),uv23.xy*c(7).y).r*color.a;
    vec3 surface=mix(base.rgb,second.rgb,first_weight);surface=mix(surface,overlay.rgb,second_weight);
    vec3 n=reconstruct_normal(texture(sampler2D(t1,s1),uv01.xy*c(2).y).rg,
        c(254).z,c(255).w,c(255).y,c(254).x,binormal_position.xyz,tangent_position.xyz);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t7,s7),uv23.zw).rgb,texture(sampler2D(t8,s8),uv45.xy).rgb,
        c(255).y,c(255).x,c(254).y,c(254).w,material,highlight);
    highlight*=texture(sampler2D(t2,s2),uv01.xy*c(2).z).rgb*c(3).rgb;
    finish_ground(vec4(surface*material+highlight,base.a));
}
