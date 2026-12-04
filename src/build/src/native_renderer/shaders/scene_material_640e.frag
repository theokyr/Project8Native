#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "scene_layered_material.glsl"

void main() {
    vec4 surface = layered_surface();
    vec3 normal = layered_normal(c(254).z, c(254).w, c(255).x);
    vec3 baked = texture(sampler2D(texture7, sampler7), r2.xy).rgb;
    vec3 mask = max(texture(sampler2D(texture8, sampler8), r2.zw).rgb, vec3(c(254).y));
    vec3 light = 2.0 * baked * mask;
    vec3 position = vec3(r3.w, r4.w, r5.w);
    vec3 view = layered_normalize(c(243).xyz - position);
    vec3 highlight = (layered_specular(normal, view, 177u) +
                      layered_specular(normal, view, 179u)) * mask;
    vec3 detail = texture(sampler2D(texture2, sampler2), r0.xy * c(2).z).rgb;
    output_color = vec4(surface.rgb * light * r8.rgb + highlight * detail * c(3).rgb, surface.a);
}
