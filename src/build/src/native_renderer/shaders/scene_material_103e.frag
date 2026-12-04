#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(push_constant) uniform MaterialRaster {
    vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;
    uint alpha_enabled;uint alpha_compare;float alpha_reference;
} raster;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;
// The retained guest variants use centroid only for the vertex-color input.
layout(location=10) centroid in vec4 r10;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
// Source rsq followed by D3D9 multiplication maps a zero vector to zero.
vec3 source_normalize(vec3 v) {
    float squared_length = dot(v, v);
    return squared_length == 0.0 ? vec3(0.0) : v * inversesqrt(squared_length);
}
void main() {
    vec4 base = texture(sampler2D(texture0, sampler0), r0.xy * c(2).x) * c(1);
    vec2 xy = texture(sampler2D(texture1, sampler1), r0.xy * c(2).y).xy;
    xy = xy * c(254).x + c(255).w;
    float z = sqrt(abs(c(255).y - dot(xy, xy) - c(254).y));
    vec3 normal = inversesqrt(abs(c(255).y)) *
        (xy.x * r3.xyz + xy.y * r4.xyz + z * r5.xyz);
    vec3 detail = texture(sampler2D(texture2, sampler2), r0.xy * c(2).z).rgb;
    vec3 additive = texture(sampler2D(texture3, sampler3), r2.xy).rgb;
    vec3 mask = texture(sampler2D(texture4, sampler4), r2.zw).rgb;
    vec3 light = scene_diffuse_lighting(normal, mask) + additive;
    float specular = 0.0;
    if (dot(normal, -c(177).xyz) > 0.0) {
        vec3 position = vec3(r3.w, r4.w, r5.w);
        vec3 view = source_normalize(c(243).xyz - position);
        vec3 halfway = source_normalize(view - c(177).xyz);
        float facing = clamp(dot(normal, halfway), 0.0, 1.0);
        // Source zero-multiply makes exponent zero yield one even for log2(0).
        specular = c(0).x == 0.0 ? 1.0 : exp2(c(0).x * log2(facing));
    }
    vec3 highlight = specular * c(178).rgb * max(mask, vec3(c(255).z));
    if (raster.alpha_enabled != 0u && !(base.a > raster.alpha_reference)) discard;
    output_color = vec4(base.rgb * light * r10.rgb + highlight * detail * c(3).rgb, base.a);
}
