#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3; layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=12) uniform texture2D shadow_texture0;
layout(set=0,binding=14) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 uv01;
layout(location=1) in vec4 uv2_unused;
layout(location=4) in vec3 normal; layout(location=5) in vec3 world;
layout(location=6) in vec3 shadow0; layout(location=7) in vec3 shadow1;
// Guest color o7 is remapped to location8 by the shared shadow vertex layout.
layout(location=8) centroid in vec4 color;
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
    vec4 visible=vec4(greaterThanEqual(-failed,vec4(c(255).w)));
    vec2 weight=fract(projected.xy*extent+c(255).x);
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
vec3 unit_or_zero(vec3 v) {
    float squared=dot(v,v);
    return squared>0.0?v*inversesqrt(squared):vec3(0.0);
}
void main() {
    vec4 base=texture(sampler2D(t0,s0),uv01.xy*c(2).x)*c(1);
    vec3 view=c(243).xyz-world;
    float fade=clamp((length(view)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(254).y-c(254).z*fade);
    vec3 upper=vec3(lessThan(shadow0,vec3(c(255).z)));
    float inside=float(shadow0.x>c(255).w)+float(shadow0.y>c(255).w)+dot(upper,upper)*c(255).z;
    float shadow=inside==c(255).y?visibility(shadow_texture0,shadow0,c(143).x):visibility(shadow_texture1,shadow1,c(143).y);
    vec3 mask=max(min(shadow+fade,c(255).z)*texture(sampler2D(t3,s3),uv2_unused.xy).rgb,vec3(c(254).x));
    // The vertex source deliberately leaves the transformed normal unnormalized.
    vec3 light=c(207).rgb+normal.x*c(208).rgb+normal.y*c(209).rgb+normal.z*c(210).rgb;
    light+=normal.x*normal.z*c(211).rgb+normal.y*normal.z*c(212).rgb+normal.x*normal.y*c(213).rgb;
    light+=(normal.z*normal.z*c(254).y-c(255).z)*c(214).rgb;
    light+=(normal.x*normal.x-normal.y*normal.y)*c(215).rgb;
    float facing=dot(normal,-c(177).xyz);
    light+=clamp(facing,0.0,1.0)*c(178).rgb*mask+texture(sampler2D(t2,s2),uv01.zw).rgb;
    float specular=0.0;
    if(facing>0.0) {
        vec3 half_direction=unit_or_zero(unit_or_zero(view)-c(177).xyz);
        float cosine=clamp(dot(half_direction,normal),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine));
    }
    vec3 highlight=specular*c(178).rgb*mask*texture(sampler2D(t1,s1),uv01.xy*c(2).z).rgb*c(3).rgb;
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(base.rgb*light*color.rgb+highlight,base.a);
}
