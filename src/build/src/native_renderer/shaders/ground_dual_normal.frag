#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 59529EEA22EB82BE / 7F96BB3455D28F5F.
// Its normalized asset fetches have zero instruction offset. Preserve the
// pinned SDK's subtexel rounding adjustment in each texture's own dimensions.
#define SAMPLE_ASSET(slot,uv) texture(sampler2D(t##slot,s##slot),(uv)+vec2(1.5/1024.0)/vec2(textureSize(t##slot,0)))
void main() {
    vec4 base=SAMPLE_ASSET(0,uv01.xy*c(2).x)*c(1);
    vec4 second=SAMPLE_ASSET(3,uv01.zw*c(5).x)*c(4);
    vec4 overlay=SAMPLE_ASSET(7,uv23.zw*c(8).x)*c(7);
    float first_weight=second.a*SAMPLE_ASSET(6,uv23.xy).r*color.a;
    float second_weight=overlay.a*SAMPLE_ASSET(8,uv23.zw*c(8).y).r*color.a;
    vec3 n0=reconstruct_normal(SAMPLE_ASSET(1,uv01.xy*c(2).y).rg,
        c(254).w,c(254).y,c(255).x,c(255).w,binormal_position.xyz,tangent_position.xyz);
    vec3 n1=reconstruct_normal(SAMPLE_ASSET(4,uv01.zw*c(5).y).rg,
        c(254).w,c(254).y,c(255).x,c(255).w,second_binormal,second_tangent);
    vec3 n=mix(n0,n1,first_weight);n=mix(n,normal_position.xyz,second_weight);
    vec3 material,highlight;
    ground_lighting(n,SAMPLE_ASSET(9,uv45.xy).rgb,SAMPLE_ASSET(10,uv45.zw).rgb,
        c(255).x,c(255).y,c(254).z,c(254).x,material,highlight);
    vec3 detail=mix(SAMPLE_ASSET(2,uv01.xy*c(2).z).rgb,
                    SAMPLE_ASSET(5,uv01.zw*c(5).z).rgb,first_weight);
    highlight*=detail;
    vec3 primary=material*base.rgb+highlight*c(3).rgb;
    vec3 secondary=material*second.rgb+highlight*c(6).rgb;
    vec3 surface=mix(primary,secondary,first_weight);surface=mix(surface,material*overlay.rgb,second_weight);
    finish_ground(vec4(surface,base.a));
}
