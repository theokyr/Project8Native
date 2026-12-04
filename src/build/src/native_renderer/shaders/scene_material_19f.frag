#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;layout(location=5) in vec4 r5;
layout(location=10) in vec4 r10;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
// Recovered 19F010CFC32DF232: baked diffuse and two specular lights.
vec3 source_normalize(vec3 v) {
    float squared_length = dot(v, v);
    return squared_length == 0.0 ? vec3(0.0) : v * inversesqrt(squared_length);
}
float source_specular(vec3 normal, vec3 view, vec3 direction) {
    if (dot(normal, -direction) <= 0.0) return 0.0;
    vec3 halfway = source_normalize(view - direction);
    float facing = clamp(dot(normal, halfway), 0.0, 1.0);
    return c(0).x == 0.0 ? 1.0 : exp2(c(0).x * log2(facing));
}
void main() {
    vec4 base = texture(sampler2D(texture0, sampler0), r0.xy * c(2).x) * c(1);
    vec2 xy = texture(sampler2D(texture1, sampler1), r0.xy * c(2).y).xy;
    xy = xy * c(254).x + c(254).z;
    float z = sqrt(abs(c(254).w - dot(xy, xy) - c(255).x));
    vec3 normal = inversesqrt(abs(c(254).w)) *
        (xy.x * r3.xyz + xy.y * r4.xyz + z * r5.xyz);
    vec3 detail = texture(sampler2D(texture2, sampler2), r0.xy * c(2).z).rgb;
    vec3 diffuse = texture(sampler2D(texture3, sampler3), r2.xy).rgb;
    vec3 mask = max(texture(sampler2D(texture4, sampler4), r2.zw).rgb, vec3(c(254).y));
    vec3 position = vec3(r3.w, r4.w, r5.w);
    vec3 view = source_normalize(c(243).xyz - position);
    vec3 highlight = source_specular(normal, view, c(177).xyz) * c(178).rgb;
    highlight += source_specular(normal, view, c(179).xyz) * c(180).rgb;
    output_color = vec4(base.rgb * 2.0 * diffuse * mask * r10.rgb +
                        highlight * mask * detail * c(3).rgb, base.a);
}
