#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=12) uniform texture2D shadow_texture0;
layout(set=0,binding=14) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0;
layout(location=5) in vec3 world;
layout(location=6) in vec3 shadow0; layout(location=7) in vec3 shadow1;
layout(location=8) in vec4 color;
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
    vec4 visible=vec4(greaterThanEqual(-failed,vec4(c(255).x)));
    vec2 weight=fract(projected.xy*extent+c(254).z);
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
void main() {
    vec4 base=texture(sampler2D(t0,s0),r0.xy)*c(0);
    float fade=clamp((length(c(243).xyz-world)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(254).y-c(254).w*fade);
    bool first=shadow0.x>0.0 && shadow0.y>0.0 && all(lessThan(shadow0,vec3(c(255).w)));
    float shadow=first?visibility(shadow_texture0,shadow0,c(143).x):visibility(shadow_texture1,shadow1,c(143).y);
    vec3 shade=max(max(min(vec3(shadow+fade),vec3(c(255).w)),vec3(c(254).x)),vec3(c(255).z));
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(base.rgb*color.rgb*shade,base.a);
}
