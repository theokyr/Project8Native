#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 uv0;
layout(location=1) in vec4 uv1;
layout(location=2) in vec4 uv2;
layout(location=3) in vec4 world_x;
layout(location=4) in vec4 world_y;
layout(location=5) in vec4 normal_and_world_z;
layout(location=8) in vec4 vertex_color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
vec3 normalize_source(vec3 v){float q=dot(v,v);return q==0.0?vec3(0.0):v*inversesqrt(abs(q));}
float source_power(float x,float exponent){return exponent==0.0?1.0:exp2(exponent*log2(x));}
void main(){
    vec3 n=normal_and_world_z.xyz;
    vec4 base=texture(sampler2D(t0,s0),uv0.zw).yxzw*c(0).yxzw;
    vec3 detail=texture(sampler2D(t1,s1),uv1.xy).xzy;
    vec3 additive=texture(sampler2D(t2,s2),uv1.zw).yxz;
    vec3 mask=max(texture(sampler2D(t3,s3),uv2.xy).zxy,vec3(c(255).z));

    vec3 sh213=n.x*c(213).zyx;
    vec3 sh212=n.y*c(212).xyz;
    vec3 sh211=n.x*c(211).xyz;
    vec3 lighting=n.x*c(208).xyz+c(207).xyz;
    lighting=n.y*c(209).zxy+lighting.zxy;
    lighting=n.z*c(210).yzx+lighting.zxy;
    lighting=sh211*n.z+lighting.zxy;
    lighting=sh212.zxy*n.z+lighting.zxy;
    lighting=sh213.yxz*n.y+lighting.zxy;
    float square_z=n.z*n.z*c(255).x-c(255).y;
    float square_xy=(n.x*n.x-n.y*n.y)*c(255).y;
    lighting=square_z*c(214).xyz+lighting.zxy;
    lighting=square_xy*c(215).zxy+lighting.zxy;
    float diffuse=clamp(dot(n,-c(177).xyz),0.0,1.0);
    lighting=diffuse*c(178).yxz*mask.zyx+lighting.zyx;

    vec3 view=normalize_source(c(243).xyz-vec3(world_x.w,world_y.w,normal_and_world_z.w));
    float specular=0.0;
    if(dot(n,-c(177).xyz)>0.0){
        vec3 half_direction=normalize_source(view-c(177).xyz);
        specular=source_power(clamp(dot(half_direction,n),0.0,1.0),c(2).x);
    }
    vec3 highlight=specular*c(178).xyz;
    highlight=highlight.zxy*mask;
    highlight=highlight.yxz*detail;
    highlight=highlight.xzy*c(1).xyz;
    vec3 rgb=(lighting+additive)*vertex_color.yxz*base.xyz+highlight.yxz;
    output_color=vec4(rgb.yxz,base.w);
}
