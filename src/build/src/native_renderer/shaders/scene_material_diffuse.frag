#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D normal_texture;
layout(set=0,binding=1) uniform sampler normal_sampler;
layout(set=0,binding=2) uniform texture2D diffuse_texture;
layout(set=0,binding=3) uniform sampler diffuse_sampler;
layout(set=0,binding=4) uniform texture2D lightmap_texture;
layout(set=0,binding=5) uniform sampler lightmap_sampler;
layout(set=0,binding=6) uniform texture2D material_texture;
layout(set=0,binding=7) uniform sampler material_sampler;
layout(set=0,binding=12) uniform texture2D shadow_texture0;
layout(set=0,binding=14) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants {uvec4 bits[];} retail_constants;
layout(location=0) in vec4 retail_o0;
layout(location=1) in vec4 retail_o1;
layout(location=2) in vec4 retail_o2;
layout(location=3) in vec4 retail_o3;
layout(location=4) in vec4 retail_o4;
layout(location=5) in vec4 retail_o5;
layout(location=6) in vec4 retail_o6;
layout(location=7) in vec4 retail_o7;
layout(location=8) in vec4 retail_o8;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MaterialConstants {vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;} material;
void main() {
    vec2 encoded_normal=texture(sampler2D(normal_texture,normal_sampler),retail_o0.xy).rg*2.0-1.0;
    float normal_z=sqrt(max(0.0,1.0-dot(encoded_normal,encoded_normal)));
    vec4 diffuse=texture(sampler2D(diffuse_texture,diffuse_sampler),retail_o0.zw);
    vec3 lightmap=texture(sampler2D(lightmap_texture,lightmap_sampler),retail_o1.xy).rgb;
    vec3 material_scale=texture(sampler2D(material_texture,material_sampler),retail_o0.xy).rgb*material.c142.x+material.c142.y;
    ivec2 shadow_size0=textureSize(shadow_texture0,0);
    ivec2 shadow_size1=textureSize(shadow_texture1,0);
    ivec2 shadow_coord0=clamp(ivec2(retail_o7.xy*vec2(shadow_size0)),ivec2(0),shadow_size0-1);
    ivec2 shadow_coord1=clamp(ivec2(retail_o8.xy*vec2(shadow_size1)),ivec2(0),shadow_size1-1);
    float depth0=texelFetch(shadow_texture0,shadow_coord0,0).r;
    float depth1=texelFetch(shadow_texture1,shadow_coord1,0).r;
    float inside0=float(all(greaterThanEqual(retail_o7.xy,vec2(0.0))) && all(lessThanEqual(retail_o7.xy,vec2(1.0))));
    float inside1=float(all(greaterThanEqual(retail_o8.xy,vec2(0.0))) && all(lessThanEqual(retail_o8.xy,vec2(1.0))));
    float visible0=mix(1.0,step(retail_o7.z-0.001,depth0),inside0);
    float visible1=mix(1.0,step(retail_o8.z-0.001,depth1),inside1);
    float shadow_visibility=min(visible0,visible1);
    output_color=vec4(diffuse.rgb,diffuse.a*uintBitsToFloat(retail_constants.bits[255].y));
}
