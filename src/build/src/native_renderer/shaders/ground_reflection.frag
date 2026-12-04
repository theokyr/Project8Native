#version 450
#extension GL_GOOGLE_include_directive : require
#define GROUND_T3_CUBE
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / FD0028D69B31F170.
vec3 source_normalize(vec3 v){float d=dot(v,v);return d==0.0?vec3(0.0):v*inversesqrt(d);}
float source_power(float x,float exponent){return exponent==0.0?1.0:exp2(exponent*log2(x));}
vec3 primary_normal(vec2 sampled) {
    vec2 xy=sampled*c(253).w+c(253).y;
    float inv=inversesqrt(abs(c(254).y));
    float z=sqrt(abs(c(254).y-dot(xy,xy)-c(253).x));
    float strength=c(3).x;
    return strength*inv*(xy.x*binormal_position.xyz+xy.y*tangent_position.xyz)
        +(c(254).y+strength*(z*inv-c(254).y))*normal_position.xyz;
}
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec3 detail=texture(sampler2D(t2,s2),uv01.xy*c(2).z).rgb;
    vec3 first=primary_normal(texture(sampler2D(t1,s1),uv01.xy*c(2).y).rg);
    vec4 layer=texture(sampler2D(t4,s4),uv23.zw*c(10).x)*c(9);
    float weight=layer.a*texture(sampler2D(t5,s5),uv23.zw*c(10).y).r;
    vec3 n=mix(first,normal_position.xyz,weight);
    vec3 material,highlight;
    ground_lighting(n,texture(sampler2D(t6,s6),uv45.xy).rgb,texture(sampler2D(t7,s7),uv45.zw).rgb,
        c(254).y,c(254).x,c(253).z,c(255).x,material,highlight);
    highlight*=detail*c(4).rgb;

    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=source_normalize(c(243).xyz-position);
    float reflection_mask=c(254).y+(detail.r-c(254).y)*c(8).x;
    float fresnel=clamp(c(254).y-c(6).x*source_power(abs(dot(view,n)),c(7).x),0.0,1.0);
    vec3 reflected=2.0*dot(view,first)*first-view;
    vec3 environment=texture(samplerCube(t3,s3),reflected).rgb*c(1).rgb;
    float amount=reflection_mask*fresnel*c(5).x;
    vec3 surface=material*(base.rgb+amount*(environment*fresnel-base.rgb))+highlight;
    surface=mix(surface,material*layer.rgb,weight);
    float alpha=base.a*color.a*(c(254).y-reflection_mask+fresnel)+weight;
    finish_ground(vec4(surface,alpha));
}
