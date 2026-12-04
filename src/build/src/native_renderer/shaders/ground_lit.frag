#version 450
#extension GL_GOOGLE_include_directive : require
#include "ground_common.glsl"
// Source family 59CF48B746C1BD62 / 9BCFA0BAF6D51D3A.
// Its normalized asset fetches have zero instruction offset. Preserve the
// pinned SDK's subtexel rounding adjustment in each texture's own dimensions.
#define SAMPLE_ASSET(slot,uv) texture(sampler2D(t##slot,s##slot),(uv)+vec2(1.5/1024.0)/vec2(textureSize(t##slot,0)))
void main() {
    vec4 base=SAMPLE_ASSET(0,uv01.xy*c(2).x)*c(1);
    vec3 n=reconstruct_normal(SAMPLE_ASSET(1,uv01.xy*c(2).y).rg,
        c(254).w,c(255).w,c(255).y,c(254).z,binormal_position.xyz,tangent_position.xyz);
    vec3 material,highlight;
    ground_lighting(n,SAMPLE_ASSET(3,uv01.zw).rgb,SAMPLE_ASSET(4,uv23.xy).rgb,
        c(255).y,c(255).x,c(254).y,c(254).x,material,highlight);
    highlight*=SAMPLE_ASSET(2,uv01.xy*c(2).z).rgb*c(3).rgb;
    finish_ground(vec4(base.rgb*material+highlight,base.a));
}
