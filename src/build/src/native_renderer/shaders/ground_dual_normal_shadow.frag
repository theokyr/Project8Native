#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / CA585AB18310A237. The three-layer
// weights match 7F96; lighting uses shadowed lightmap and two specular lights.
vec3 unit_or_zero(vec3 value) {
    float squared=dot(value,value);
    return squared>0.0?value*inversesqrt(squared):vec3(0.0);
}
float specular_for_light(vec3 normal,vec3 view,vec3 direction) {
    if(dot(normal,-direction)<=0.0)return 0.0;
    float cosine=clamp(dot(normal,unit_or_zero(unit_or_zero(view)-direction)),0.0,1.0);
    return c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine));
}
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec4 second=texture(sampler2D(t3,s3),uv01.zw*c(5).x)*c(4);
    vec4 overlay=texture(sampler2D(t7,s7),uv23.zw*c(8).x)*c(7);
    float first_weight=second.a*texture(sampler2D(t6,s6),uv23.xy).r*color.a;
    float second_weight=overlay.a*texture(sampler2D(t8,s8),uv23.zw*c(8).y).r*color.a;
    vec3 n0=reconstruct_normal(texture(sampler2D(t1,s1),uv01.xy*c(2).y).rg,
        c(254).w,c(255).w,c(255).x,c(254).y,binormal_position.xyz,tangent_position.xyz);
    vec3 n1=reconstruct_normal(texture(sampler2D(t4,s4),uv01.zw*c(5).y).rg,
        c(254).w,c(255).w,c(255).x,c(254).y,second_binormal,second_tangent);
    vec3 normal=mix(mix(n0,n1,first_weight),normal_position.xyz,second_weight);
    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=c(243).xyz-position;
    float fade=clamp((length(view)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(255).y-2.0*fade);
    bool first=shadow0.x>0.0 && shadow0.y>0.0 && all(lessThan(shadow0,vec3(c(255).x)));
    float shadow=first?shadow_visibility(shadow_texture0,shadow0,c(143).x,c(254).z):
                       shadow_visibility(shadow_texture1,shadow1,c(143).y,c(254).z);
    vec3 mask=max(min(shadow+fade,c(255).x)*texture(sampler2D(t10,s10),uv45.zw).rgb,vec3(c(254).x));
    vec3 material=texture(sampler2D(t9,s9),uv45.xy).rgb*mask*color.rgb;
    float primary_specular=specular_for_light(normal,view,c(177).xyz);
    float secondary_specular=specular_for_light(normal,view,c(179).xyz);
    vec3 highlight=(primary_specular*c(178).rgb+secondary_specular*c(180).rgb)*mask;
    vec3 detail=mix(texture(sampler2D(t2,s2),uv01.xy*c(2).z).rgb,
                    texture(sampler2D(t5,s5),uv01.zw*c(5).z).rgb,first_weight);
    highlight*=detail;
    vec3 first_color=material*base.rgb+highlight*c(3).rgb;
    vec3 second_color=material*second.rgb+highlight*c(6).rgb;
    vec3 surface=mix(first_color,second_color,first_weight);
    surface=mix(surface,material*overlay.rgb,second_weight);
    finish_ground(vec4(surface,base.a));
}
