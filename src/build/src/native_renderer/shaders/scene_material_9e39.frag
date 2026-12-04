#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "scene_layered_material.glsl"
#include "scene_diffuse_lighting.glsl"

void main() {
    vec4 surface = layered_surface();
    vec3 normal = layered_normal(c(254).y, c(255).y, c(255).w);
    vec3 additive = texture(sampler2D(texture7, sampler7), r2.xy).rgb;
    vec3 mask = texture(sampler2D(texture8, sampler8), r2.zw).rgb;
    vec3 light = scene_diffuse_lighting(normal, mask) + additive;
    vec3 position = vec3(r3.w, r4.w, r5.w);
    vec3 view = layered_normalize(c(243).xyz - position);
    vec3 highlight = layered_specular(normal, view, 177u) * max(mask, vec3(c(255).z));
    vec3 detail = texture(sampler2D(texture2, sampler2), r0.xy * c(2).z).rgb;
    output_color = vec4(surface.rgb * light * r8.rgb + highlight * detail * c(3).rgb, surface.a);
}
