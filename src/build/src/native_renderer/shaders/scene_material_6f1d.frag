#version 450
#extension GL_EXT_samplerless_texture_functions : require

layout(set=0,binding=0) uniform texture2D texture0;
layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;
layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;
layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3;
layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4;
layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants {
    uvec4 bits[];
} constants;

layout(location=0) in vec4 base_coordinates;
layout(location=2) in vec4 material_coordinates;
layout(location=3) in vec4 tangent_axis;
layout(location=4) in vec4 bitangent_axis;
layout(location=5) in vec4 normal_axis;
layout(location=8) in vec4 vertex_light;
layout(location=0) out vec4 output_color;

vec4 c(uint index) { return uintBitsToFloat(constants.bits[index]); }

void main() {
    vec4 base = texture(sampler2D(texture0, sampler0),
                        base_coordinates.xy * c(2).x).yxzw * c(1).yxzw;
    vec2 encoded_normal = texture(sampler2D(texture1, sampler1),
                                  base_coordinates.xy * c(2).y).xy;
    vec3 detail = texture(sampler2D(texture2, sampler2),
                          base_coordinates.xy * c(2).z).xyz;
    vec3 diffuse = texture(sampler2D(texture3, sampler3),
                           material_coordinates.xy).yxz;
    vec3 mask_sample = texture(sampler2D(texture4, sampler4),
                               material_coordinates.zw).xyz;
    vec3 mask = max(mask_sample.zxy, vec3(c(255).z));

    vec2 normal_xy = encoded_normal * c(254).x + c(255).w;
    float normal_scale = inversesqrt(abs(c(255).y));
    float normal_z = sqrt(abs(c(255).y -
                         (dot(normal_xy, normal_xy) + c(254).y)));
    float nx = normal_xy.x * normal_scale;
    float ny = normal_xy.y * normal_scale;
    float nz = normal_z * normal_scale;
    // The captured vertex basis stores its Y/Z axes in this channel order.
    vec3 tangent_part = ny * bitangent_axis.xyz;
    vec3 mixed_part = nx * tangent_axis.zxy + tangent_part.zxy;
    vec3 normal = nz * normal_axis.xzy + mixed_part.yxz;

    vec3 eye_delta = c(243).xyz - vec3(tangent_axis.w, bitangent_axis.w,
                                         normal_axis.w);
    float eye_scale = inversesqrt(abs(dot(eye_delta.zxy, eye_delta.zxy)));
    vec3 view_delta = eye_delta * eye_scale - c(177).xyz;
    float view_scale = inversesqrt(abs(dot(view_delta.zxy, view_delta.zxy)));
    vec3 view = view_delta.zyx * view_scale;
    float light_dot = dot(normal.yxz, -c(177).zxy);
    float facing = clamp(light_dot, 0.0, 1.0);

    vec3 lighting = normal.x * c(208).xzy + c(207).xzy;
    lighting = normal.z * c(209).yxz + lighting.zxy;
    lighting = normal.y * c(210).zxy + lighting.zyx;
    vec3 cross_x = normal.x * c(211).zyx;
    vec3 cross_z = normal.z * c(212).xyz;
    vec3 cross_xz = normal.x * c(213).zyx;
    // Cross and squared-normal terms come from the live light coefficients.
    lighting = cross_x.yxz * normal.y + lighting.zxy;
    lighting = cross_z * normal.y + lighting.zxy;
    lighting = cross_xz.xzy * normal.z + lighting.zxy;
    vec3 squared_terms = normal.yxz * c(255).xyy;
    squared_terms = squared_terms.zyx * normal.zxy;
    lighting = (squared_terms.z - c(255).y) * c(214).yzx + lighting.zxy;
    lighting = (squared_terms.y - squared_terms.x) * c(215).xyz +
               lighting.zxy;
    lighting = facing * c(178).yxz * mask.zyx + lighting.yxz;

    float highlight = 0.0;
    // Source r2.w holds the raw normal/light dot at instruction 43.
    if (light_dot > 0.0) {
        float cosine = clamp(dot(view.xzy, normal.yxz), 0.0, 1.0);
        highlight = exp2(c(0).x * log2(cosine));
    }
    vec3 specular = highlight * c(178).xyz;
    vec3 masked_specular = specular.zxy * mask;
    vec3 secondary = masked_specular.yxz * detail.xzy;
    secondary = secondary.xzy * c(3).xyz;
    secondary = secondary.yxz;

    vec3 shaded = base.rgb * ((lighting + diffuse) * vertex_light.yxz) +
                  secondary;
    output_color = vec4(shaded.yxz, base.a);
}
