#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3; layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=12) uniform texture2D shadow_texture0;
layout(set=0,binding=14) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 uv01; layout(location=1) in vec4 uv2_unused;
layout(location=4) in vec3 normal; layout(location=5) in vec3 world;
layout(location=6) in vec3 shadow0; layout(location=7) in vec3 shadow1;
layout(location=8) centroid in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint row) {return uintBitsToFloat(constants.bits[row]);}
vec4 sample_material(texture2D image,sampler state,vec2 uv) {
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
float depth(texture2D target,ivec2 pixel) {
    float value=texelFetch(target,clamp(pixel,ivec2(0),textureSize(target,0)-1),0).r;
    // Captured tf14/tf15 are float24 resolves; native shadow targets keep D32.
    // Normal float24 values truncate three mantissa bits. Keep the existing
    // behavior below the qualified normalized range, as for 83ED.
    if(value<0.00006103515625)return value;
    return uintBitsToFloat(floatBitsToUint(value)&0xfffffff8u);
}
float visibility(texture2D target,vec3 projected,float extent,float threshold) {
    ivec2 base=ivec2(floor(projected.xy*vec2(textureSize(target,0))-0.5+1.5/1024.0));
    vec4 taps=vec4(depth(target,base),depth(target,base+ivec2(1,0)),
                   depth(target,base+ivec2(0,1)),depth(target,base+ivec2(1)));
    vec4 failed=vec4(greaterThan(vec4(projected.z),taps));
    vec4 visible=vec4(greaterThanEqual(-failed,vec4(threshold)));
    vec2 weight=fract(projected.xy*extent+c(255).y);
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
void main() {
    vec4 base=sample_material(t0,s0,uv01.xy*c(1).x)*c(0);
    float fade=clamp((length(c(243).xyz-world)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(254).y-c(254).z*fade);
    vec3 upper=vec3(lessThan(shadow0,vec3(c(255).w)));
    float inside=float(shadow0.x>0.0)+float(shadow0.y>0.0)+dot(upper,upper)*c(255).w;
    // The second cascade uses scalar SGE against zero; the first uses c255.x.
    float shadow=inside==c(255).z?visibility(shadow_texture0,shadow0,c(143).x,c(255).x):visibility(shadow_texture1,shadow1,c(143).y,0.0);
    vec3 mask=max(min(shadow+fade,c(255).w)*sample_material(t3,s3,uv2_unused.xy).rgb,vec3(c(254).x));
    vec3 light=c(207).rgb+normal.x*c(208).rgb+normal.y*c(209).rgb+normal.z*c(210).rgb;
    light+=normal.x*normal.z*c(211).rgb+normal.y*normal.z*c(212).rgb+normal.x*normal.y*c(213).rgb;
    light+=(normal.z*normal.z*c(254).y-c(255).w)*c(214).rgb+(normal.x*normal.x-normal.y*normal.y)*c(215).rgb;
    light+=clamp(dot(normal,-c(177).xyz),0.0,1.0)*c(178).rgb*mask+sample_material(t2,s2,uv01.zw).rgb;
    base.a*=color.a*sample_material(t1,s1,uv01.xy*c(1).y).r;
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(base.rgb*light*color.rgb,base.a);
}
