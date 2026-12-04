#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3;layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4;layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5;layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6;layout(set=0,binding=13) uniform sampler sampler6;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;layout(location=3) in vec4 r3;
layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;layout(location=8) in vec4 r8;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
vec3 source_normalize(vec3 v) {
    float squared_length = dot(v, v);
    return squared_length == 0.0 ? vec3(0.0) : v * inversesqrt(squared_length);
}
vec4 sample_material(texture2D image,sampler state,vec2 uv) {
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
void main() {
    vec4 base = sample_material(texture0,sampler0,r0.xy * c(2).x) * c(1);
    vec2 xy = sample_material(texture1,sampler1,r0.xy * c(2).y).xy;
    xy = xy * c(254).x + c(255).w;
    float z = sqrt(abs(c(255).y - dot(xy, xy) - c(254).y));
    vec3 normal = inversesqrt(abs(c(255).y)) *
        (xy.x * r3.xyz + xy.y * r4.xyz + z * r5.xyz);
    vec3 detail = sample_material(texture2,sampler2,r0.xy * c(2).z).rgb;
    vec4 layer = sample_material(texture3,sampler3,r1.xy * c(5).x) * c(4);
    float layer_mask = sample_material(texture4,sampler4,r1.xy * c(5).y).r;
    vec3 additive = sample_material(texture5,sampler5,r2.xy).rgb;
    vec3 mask = sample_material(texture6,sampler6,r2.zw).rgb;
    // The source blends diffuse colors; the overlay never changes the normal.
    float weight = layer.a * layer_mask * r8.a;
    vec3 surface = base.rgb + weight * (layer.rgb - base.rgb);
    vec3 light = scene_diffuse_lighting(normal, mask) + additive;
    float specular = 0.0;
    if (dot(normal, -c(177).xyz) > 0.0) {
        vec3 position = vec3(r3.w, r4.w, r5.w);
        vec3 view = source_normalize(c(243).xyz - position);
        vec3 halfway = source_normalize(view - c(177).xyz);
        float facing = clamp(dot(normal, halfway), 0.0, 1.0);
        specular = c(0).x == 0.0 ? 1.0 : exp2(c(0).x * log2(facing));
    }
    vec3 highlight = specular * c(178).rgb * max(mask, vec3(c(255).z));
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color = vec4(surface * light * r8.rgb + highlight * detail * c(3).rgb, base.a);
}
