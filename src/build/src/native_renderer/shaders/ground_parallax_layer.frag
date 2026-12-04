#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / 503F0C1502886287.
void main() {
    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=normalize(c(243).xyz-position);
    float height=texture(sampler2D(t3,s3),uv01.xy).a;
    float displacement=(height+c(2).x)*c(1).x;
    vec2 offset=vec2(dot(view,binormal_position.xyz),dot(view,tangent_position.xyz));
    offset*=displacement*c(255).xy;

    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(4).x+offset)*c(3);
    vec4 second=texture(sampler2D(t4,s4),uv01.zw*c(7).x);
    float weight=second.a*texture(sampler2D(t7,s7),uv01.zw).r*c(6).w*color.a;
    vec3 n0=reconstruct_normal(texture(sampler2D(t1,s1),uv01.xy*c(4).y+offset).rg,
        c(254).w,c(255).x,c(255).y,c(254).y,binormal_position.xyz,tangent_position.xyz);
    vec3 n1=reconstruct_normal(texture(sampler2D(t5,s5),uv01.zw*c(7).y).rg,
        c(254).w,c(255).x,c(255).y,c(254).y,second_binormal,second_tangent);
    vec3 n=mix(n0,n1,weight);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t8,s8),uv23.xy).rgb,texture(sampler2D(t9,s9),uv23.zw).rgb,
        c(255).y,c(255).z,c(254).z,c(254).x,material,highlight);
    vec3 detail=mix(texture(sampler2D(t2,s2),uv01.xy*c(4).z+offset).rgb,
                    texture(sampler2D(t6,s6),uv01.zw*c(7).z).rgb,weight);
    highlight*=detail;
    vec3 primary=material*base.rgb+highlight*c(5).rgb;
    vec3 secondary=material*second.rgb+highlight*c(8).rgb;
    finish_ground(vec4(mix(primary,secondary,weight),base.a));
}
