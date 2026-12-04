#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3; layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4; layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=12) uniform texture2D shadow_texture0;
layout(set=0,binding=14) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 uv01; layout(location=1) in vec4 uv23; layout(location=2) in vec2 uv4;
layout(location=3) in vec4 binormal_position; layout(location=4) in vec4 tangent_position; layout(location=5) in vec4 normal_position;
layout(location=6) in vec3 shadow0; layout(location=7) in vec3 shadow1; layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint row) { return uintBitsToFloat(constants.bits[row]); }
float depth(texture2D target,ivec2 pixel) {
    return texelFetch(target,clamp(pixel,ivec2(0),textureSize(target,0)-1),0).r;
}
float visibility(texture2D target,vec3 projected,float extent) {
    ivec2 base=ivec2(floor(projected.xy*vec2(textureSize(target,0))-0.5));
    vec4 taps=vec4(depth(target,base),depth(target,base+ivec2(1,0)),
                   depth(target,base+ivec2(0,1)),depth(target,base+ivec2(1)));
    vec4 failed=vec4(greaterThan(vec4(projected.z),taps));
    vec4 visible=vec4(greaterThanEqual(-failed,vec4(c(254).y)));
    vec2 weight=fract(projected.xy*extent+c(254).z);
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
vec3 source_normalize(vec3 value) {
    float squared=dot(value,value);
    return squared==0.0?vec3(0.0):value*inversesqrt(squared);
}
void main() {
    vec2 xy=texture(sampler2D(t0,s0),uv01.xy).rg*c(254).w+c(255).w;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(254).y));
    vec3 n=(xy.x*tangent_position.xyz+xy.y*binormal_position.xyz+z*normal_position.xyz)*inversesqrt(abs(c(255).y));
    vec3 world=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    float fade=clamp((length(c(243).xyz-world)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(255).x-2.0*fade);
    bool first=shadow0.x>c(254).y && shadow0.y>c(254).y && all(lessThan(shadow0,vec3(c(255).y)));
    float shadow=first?visibility(shadow_texture0,shadow0,c(143).x):visibility(shadow_texture1,shadow1,c(143).y);
    vec3 mask=max(min(shadow+fade,c(255).y)*texture(sampler2D(t4,s4),uv4).rgb,vec3(c(254).x));
    vec3 light=c(207).rgb+n.x*c(208).rgb+n.y*c(209).rgb+n.z*c(210).rgb;
    light+=n.x*n.z*c(211).rgb+n.y*n.z*c(212).rgb+n.x*n.y*c(213).rgb;
    light+=(n.z*n.z*c(255).x-c(255).y)*c(214).rgb;
    light+=(n.x*n.x-n.y*n.y)*c(215).rgb;
    light+=clamp(dot(n,-c(177).xyz),0.0,1.0)*c(178).rgb*mask;
    light+=texture(sampler2D(t3,s3),uv23.zw).rgb;
    vec4 base=texture(sampler2D(t1,s1),uv01.zw)*c(0);
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    vec3 detail=texture(sampler2D(t2,s2),uv23.xy).rgb;
    vec3 view=source_normalize(c(243).xyz-world);
    vec3 halfway=source_normalize(view-c(177).xyz);
    float specular=dot(n,-c(177).xyz)>0.0?pow(clamp(dot(n,halfway),0.0,1.0),c(2).x):0.0;
    output_color=vec4(base.rgb*light*color.rgb+specular*c(178).rgb*mask*detail*c(1).rgb,base.a);
}
