#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Source-guided EE86 lighting candidate. The four guest fetches are
// tf0/tf1/tf2/tf13; no guest shadow texture fetch occurs in this program.
// Deck frame1456/order161 matches coverage/depth and 121 of 126 changed
// MSAA RGB samples. Keep the remaining material behavior provisional.
layout(set=0,binding=0) uniform texture2D normal_texture;
layout(set=0,binding=1) uniform sampler normal_sampler;
layout(set=0,binding=2) uniform texture2D base_texture;
layout(set=0,binding=3) uniform sampler base_sampler;
layout(set=0,binding=4) uniform texture2D detail_texture;
layout(set=0,binding=5) uniform sampler detail_sampler;
layout(set=0,binding=6) uniform texture2D mask_texture;
layout(set=0,binding=7) uniform sampler mask_sampler;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants {uvec4 bits[];} constants;
layout(location=0) in vec4 o0;
layout(location=1) in vec4 o1;
layout(location=2) in vec4 o2;
layout(location=3) in vec4 o3;
layout(location=4) in vec4 o4;
layout(location=5) in vec4 o5;
layout(location=6) in vec4 o6;
layout(location=7) in vec4 o7;
layout(location=8) in vec4 o8;
layout(location=0) out vec4 output_color;

vec4 c(uint index) { return uintBitsToFloat(constants.bits[index]); }
vec3 normalized_or_zero(vec3 v) {
    float squared=dot(v,v);
    return squared>0.0?v*inversesqrt(squared):vec3(0.0);
}
float source_power(float x,float exponent) {
    return exponent==0.0?1.0:exp2(exponent*log2(max(x,1.0e-30)));
}
vec3 environment_light(vec3 n) {
    vec3 value=c(207).rgb+n.x*c(208).rgb+n.y*c(209).rgb+n.z*c(210).rgb;
    value+=n.x*n.z*c(211).rgb+n.y*n.z*c(212).rgb+n.x*n.y*c(213).rgb;
    value+=(n.z*n.z*c(255).x-c(255).y)*c(214).rgb;
    value+=(n.x*n.x-n.y*n.y)*c(255).y*c(215).rgb;
    return value;
}
void main() {
    vec2 encoded=texture(sampler2D(normal_texture,normal_sampler),o0.xy).xy;
    vec2 xy=encoded*c(254).y+c(255).w;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(255).z));
    vec3 n=xy.x*o2.xyz+xy.y*o3.xyz+z*o4.xyz;
    vec3 view=normalized_or_zero(c(243).xyz-vec3(o2.w,o3.w,o4.w));
    vec4 base=texture(sampler2D(base_texture,base_sampler),o0.zw)*c(0);
    vec3 detail=texture(sampler2D(detail_texture,detail_sampler),o1.xy).rgb;
    vec3 mask=max(texture(sampler2D(mask_texture,mask_sampler),o5.xy).rgb,vec3(c(254).x));
    float diffuse=clamp(dot(n,-c(177).xyz),0.0,1.0);
    vec3 half_vector=normalized_or_zero(view-c(177).xyz);
    float specular=source_power(clamp(dot(n,half_vector),0.0,1.0),c(2).x);
    vec3 lighting=environment_light(n)*c(254).y+diffuse*c(178).rgb*mask;
    vec3 highlight=specular*c(178).rgb*mask*detail*c(1).rgb;
    output_color=vec4(base.rgb*lighting+highlight,base.a);
}
