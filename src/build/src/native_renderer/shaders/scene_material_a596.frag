#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3; layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4; layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5; layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=12) uniform texture2D t6; layout(set=0,binding=13) uniform sampler s6;
layout(set=0,binding=14) uniform texture2D shadow_texture0;
layout(set=0,binding=16) uniform texture2D shadow_texture1;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4;
layout(location=5) in vec4 r5;
layout(location=6) in vec3 shadow0; layout(location=7) in vec3 shadow1; layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint row) { return uintBitsToFloat(constants.bits[row]); }
vec4 sample_material(texture2D image,sampler state,vec2 uv) {
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
float depth(texture2D target,ivec2 pixel) {
    return texelFetch(target,clamp(pixel,ivec2(0),textureSize(target,0)-1),0).r;
}
float visibility(texture2D target,vec3 projected,float extent) {
    // Preserve four source half-texel offsets and the SDK's subtexel correction.
    ivec2 base=ivec2(floor(projected.xy*vec2(textureSize(target,0))-0.5+1.5/1024.0));
    vec4 taps=vec4(depth(target,base),depth(target,base+ivec2(1,0)),
                   depth(target,base+ivec2(0,1)),depth(target,base+ivec2(1)));
    vec4 failed=vec4(greaterThan(vec4(projected.z),taps));
    vec4 visible=vec4(greaterThanEqual(-failed,vec4(c(255).w)));
    vec2 weight=fract(projected.xy*extent+c(254).z);
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
void main() {
    vec4 base=sample_material(t0,s0,r0.xy*c(2).x)*c(1);
    vec2 xy=sample_material(t1,s1,r0.xy*c(2).y).xy*c(254).w+c(254).y;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(255).w));
    vec3 n=(xy.x*r3.xyz+xy.y*r4.xyz+z*r5.xyz)*inversesqrt(abs(c(255).y));
    vec3 view=c(243).xyz-vec3(r3.w,r4.w,r5.w);
    float fade=clamp((length(view)-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(c(255).x-2.0*fade);
    vec3 upper=vec3(lessThan(shadow0,vec3(c(255).y)));
    float inside=float(shadow0.x>0.0)+float(shadow0.y>0.0)+dot(upper,upper)*c(255).y;
    float shadow=inside==c(255).z?visibility(shadow_texture0,shadow0,c(143).x):visibility(shadow_texture1,shadow1,c(143).y);
    vec3 mask=max(min(shadow+fade,c(255).y)*sample_material(t6,s6,r2.zw).rgb,vec3(c(254).x));
    vec3 light=c(207).rgb+n.x*c(208).rgb+n.y*c(209).rgb+n.z*c(210).rgb;
    light+=n.x*n.z*c(211).rgb+n.y*n.z*c(212).rgb+n.x*n.y*c(213).rgb;
    light+=(n.z*n.z*c(255).x-c(255).y)*c(214).rgb+(n.x*n.x-n.y*n.y)*c(215).rgb;
    float facing=dot(n,-c(177).xyz);
    light+=clamp(facing,0.0,1.0)*c(178).rgb*mask+sample_material(t5,s5,r2.xy).rgb;
    float specular=0.0;
    if(facing>0.0) {
        float cosine=clamp(dot(n,safe_normalize(safe_normalize(view)-c(177).xyz)),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine));
    }
    vec3 highlight=specular*c(178).rgb*mask*sample_material(t2,s2,r0.xy*c(2).z).rgb*c(3).rgb;
    vec4 layer=sample_material(t3,s3,r0.zw*c(5).x)*c(4);
    float weight=layer.a*sample_material(t4,s4,r0.zw*c(5).y).r*color.a;
    base.rgb+=weight*(layer.rgb-base.rgb);
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(base.rgb*light*color.rgb+highlight,base.a);
}
