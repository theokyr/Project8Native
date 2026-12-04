#version 450
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform textureCube texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec2 uv;
layout(location=1) in vec4 world_position;
layout(location=2) in vec4 vertex_color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
vec3 safe_normalize(vec3 v){float d=dot(v,v);return d==0.0?vec3(0.0):v*inversesqrt(d);}
void main() {
    vec4 normal_sample=texture(sampler2D(texture1,sampler1),uv);
    vec3 normal=safe_normalize(normal_sample.xyz*2.0-1.0);
    vec3 view=safe_normalize(c(243).xyz-world_position.xyz);
    vec3 reflected=reflect(-view,normal);
    vec3 environment=texture(samplerCube(texture2,sampler2),reflected).rgb;
    vec4 base=texture(sampler2D(texture0,sampler0),uv);
    output_color=vec4(base.rgb*vertex_color.rgb+environment*normal_sample.a,
                      base.a*vertex_color.a);
}
