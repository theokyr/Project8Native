#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / BD11F8B1B1895BDF.
void main() {
    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=normalize(c(243).xyz-position);
    float height=texture(sampler2D(t3,s3),uv01.xy).a;
    float displacement=(height+c(2).x)*c(1).x;
    vec2 offset=vec2(dot(view,binormal_position.xyz),dot(view,tangent_position.xyz))*displacement;
    vec2 base_uv=uv01.xy*c(4).x+offset;
    vec2 normal_uv=uv01.xy*c(4).y+offset;
    vec2 detail_uv=uv01.xy*c(4).z+offset;
    vec4 base=texture(sampler2D(t0,s0),base_uv)*c(3);
    vec3 n=reconstruct_normal(texture(sampler2D(t1,s1),normal_uv).rg,
        c(254).x,c(255).x,c(255).y,c(254).z,binormal_position.xyz,tangent_position.xyz);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t4,s4),uv23.xy).rgb,texture(sampler2D(t5,s5),uv23.zw).rgb,
        c(255).y,c(255).z,c(254).y,c(254).w,material,highlight);
    highlight*=texture(sampler2D(t2,s2),detail_uv).rgb*c(5).rgb;
    finish_ground(vec4(base.rgb*material+highlight,base.a));
}
