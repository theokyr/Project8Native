#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=12) uniform texture2D shadow_texture0;
layout(set=0,binding=14) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1;
layout(location=2) in vec4 r2; layout(location=3) in vec2 r3;
layout(location=4) in vec3 normal; layout(location=5) in vec3 world;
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
    vec4 visible=vec4(greaterThanEqual(-failed,vec4(c(254).x)));
    vec2 weight=fract(projected.xy*extent+c(255).w);
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
void main() {
    vec4 base=texture(sampler2D(t0,s0),r0.xy)*c(0);
    float fade=clamp((length(c(243).xyz-world)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(255).z-c(254).y*fade);
    vec3 upper=vec3(lessThan(shadow0,vec3(c(255).x)));
    float inside=float(shadow0.x>0.0)+float(shadow0.y>0.0)+dot(upper,upper)*c(255).x;
    float shadow=inside==c(255).y?visibility(shadow_texture0,shadow0,c(143).x):visibility(shadow_texture1,shadow1,c(143).y);
    vec3 mask=max(min(shadow+fade,c(255).x)*texture(sampler2D(t2,s2),r3).rgb,vec3(c(254).z));
    vec3 light=c(207).rgb+normal.x*c(208).rgb+normal.y*c(209).rgb+normal.z*c(210).rgb;
    light+=normal.x*normal.z*c(211).rgb+normal.y*normal.z*c(212).rgb+normal.x*normal.y*c(213).rgb;
    light+=(normal.z*normal.z*c(255).z-c(255).x)*c(214).rgb;
    light+=(normal.x*normal.x-normal.y*normal.y)*c(215).rgb;
    light+=clamp(dot(normal,-c(177).xyz),0.0,1.0)*c(178).rgb*mask;
    light+=texture(sampler2D(t1,s1),r2.zw).rgb;
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(base.rgb*light*color.rgb,base.a);
}
