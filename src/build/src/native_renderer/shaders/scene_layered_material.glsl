// Shared material inputs for 9E393E5674A00503 and 640ED488BF674924.
// Their normal constants and lighting programs are selected by each caller.
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5; layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6; layout(set=0,binding=13) uniform sampler sampler6;
layout(set=0,binding=14) uniform texture2D texture7; layout(set=0,binding=15) uniform sampler sampler7;
layout(set=0,binding=16) uniform texture2D texture8; layout(set=0,binding=17) uniform sampler sampler8;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=8) in vec4 r8;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }

vec4 layered_surface(vec2 first_uv, vec2 second_uv) {
    vec4 base = texture(sampler2D(texture0, sampler0), r0.xy * c(2).x) * c(1);
    vec4 first = texture(sampler2D(texture3, sampler3), first_uv * c(5).x) * c(4);
    vec4 second = texture(sampler2D(texture5, sampler5), second_uv * c(7).x) * c(6);
    float first_weight = first.a * texture(sampler2D(texture4, sampler4), first_uv * c(5).y).r * r8.a;
    float second_weight = second.a * texture(sampler2D(texture6, sampler6), second_uv * c(7).y).r * r8.a;
    // Each overlay uses vertex alpha, permits extrapolation, and preserves base alpha.
    vec3 surface = base.rgb + first_weight * (first.rgb - base.rgb);
    surface += second_weight * (second.rgb - surface);
    return vec4(surface, base.a);
}
vec4 layered_surface() { return layered_surface(r0.zw, r1.xy); }

vec3 layered_normal(float offset, float one, float zero) {
    vec2 xy = texture(sampler2D(texture1, sampler1), r0.xy * c(2).y).xy * c(254).x + offset;
    float z = sqrt(abs(one - dot(xy, xy) - zero));
    // The source uses this basis directly; it does not normalize the result.
    return inversesqrt(abs(one)) * (xy.x * r3.xyz + xy.y * r4.xyz + z * r5.xyz);
}

vec3 layered_normalize(vec3 v) {
    float squared_length = dot(v, v);
    // Source rsq followed by D3D9 multiplication maps a zero vector to zero.
    return squared_length == 0.0 ? vec3(0.0) : v * inversesqrt(squared_length);
}

vec3 layered_specular(vec3 normal, vec3 view, uint light) {
    if (dot(normal, -c(light).xyz) <= 0.0) return vec3(0.0);
    vec3 halfway = layered_normalize(view - c(light).xyz);
    float facing = clamp(dot(normal, halfway), 0.0, 1.0);
    // Source zero-multiply yields one for exponent zero, including log2(0).
    float specular = c(0).x == 0.0 ? 1.0 : exp2(c(0).x * log2(facing));
    return specular * c(light + 1u).rgb;
}
