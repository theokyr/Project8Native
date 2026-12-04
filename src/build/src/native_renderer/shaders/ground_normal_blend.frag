#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 5F660D40B7EA01EC / E8B122E1AB2E9770.
// Both normal maps use the same tangent frame, with independent strengths.
vec3 scaled_normal(vec2 sampled,float strength) {
    vec2 xy=sampled*c(254).z+c(255).x;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(254).x));
    float inverse_length=inversesqrt(abs(c(255).y));
    return strength*inverse_length*(xy.x*binormal_position.xyz+xy.y*tangent_position.xyz)
        +(c(255).y+strength*(z*inverse_length-c(255).y))*normal_position.xyz;
}
void main() {
    vec3 first=scaled_normal(texture(sampler2D(t0,s0),uv01.xy*c(1).x).rg,c(2).x);
    vec3 second=scaled_normal(texture(sampler2D(t1,s1),uv01.xy*c(1).y).rg,c(3).x);
    vec3 n=mix(first,second,texture(sampler2D(t2,s2),uv01.xy*c(1).y).r);
    vec4 base=texture(sampler2D(t3,s3),uv01.zw*c(5).x)*c(4);
    vec4 overlay=texture(sampler2D(t5,s5),uv23.xy*c(8).x)*c(7);
    float weight=overlay.a*texture(sampler2D(t7,s7),uv23.xy*c(8).z).r*color.a;
    vec3 surface=mix(base.rgb,overlay.rgb,weight);
    vec3 detail=mix(texture(sampler2D(t4,s4),uv01.zw*c(5).y).rgb,
                    texture(sampler2D(t6,s6),uv23.xy*c(8).y).rgb,weight);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t8,s8),uv23.zw).rgb,
        texture(sampler2D(t9,s9),uv45.xy).rgb,c(255).y,c(255).z,c(254).y,c(254).w,material,highlight);
    finish_ground(vec4(surface*material+highlight*detail*c(6).rgb,base.a));
}
