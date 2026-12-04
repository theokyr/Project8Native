#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 uv0;
layout(location=2) in vec4 uv12;
layout(location=3) in vec4 surface_normal;
layout(location=4) in vec4 world_position;
layout(location=7) in vec4 vertex_color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
vec3 normalize_source(vec3 v){float q=dot(v,v);return q==0.0?vec3(0.0):v*inversesqrt(abs(q));}
float source_power(float x,float exponent){return exponent==0.0?1.0:exp2(exponent*log2(x));}
float directional_specular(vec3 normal,vec3 view,vec3 light){
    if(dot(normal,-light)<=0.0)return 0.0;
    vec3 half_direction=normalize_source(view-light);
    return source_power(clamp(dot(half_direction,normal),0.0,1.0),c(0).x);
}
void main(){
    vec2 detail_uv=uv0.xy*c(2).z;
    vec2 base_uv=uv0.xy*c(2).x;
    vec3 detail=texture(sampler2D(t1,s1),detail_uv).zyx;
    vec3 mask=texture(sampler2D(t3,s3),uv12.zw).rgb;
    vec3 diffuse=texture(sampler2D(t2,s2),uv12.xy).rgb;
    vec4 base=texture(sampler2D(t0,s0),base_uv).yxzw*c(1).yxzw;
    vec3 n=surface_normal.xyz;
    vec3 view=normalize_source(c(243).xyz-world_position.xyz);
    vec3 lit=(mask+diffuse).yxz*max(mask.yzx,vec3(c(255).x)).xzy;
    lit*=vertex_color.yxz;

    // This source family carries two directional highlights through the
    // same normal, light mask and detail texture.
    float first=directional_specular(n,view,c(177).xyz);
    float second=directional_specular(n,view,c(179).xyz);
    vec3 spec=first*c(178).zxy+second*c(180).zxy;
    spec=spec.zxy*max(mask.yzx,vec3(c(255).x));
    spec=spec.yxz*detail;
    spec=spec.zyx*c(3).xyz;
    vec3 color=lit*base.xyz+spec.yxz;
    output_color=vec4(color.yxz,base.w);
}
