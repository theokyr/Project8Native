#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0; layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1; layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2; layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3; layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4; layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5; layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=12) uniform texture2D t6; layout(set=0,binding=13) uniform sampler s6;
layout(set=0,binding=14) uniform texture2D t7; layout(set=0,binding=15) uniform sampler s7;
layout(set=0,binding=16) uniform texture2D t8; layout(set=0,binding=17) uniform sampler s8;
layout(set=0,binding=18) uniform texture2D t9; layout(set=0,binding=19) uniform sampler s9;
layout(set=0,binding=20,std430) readonly buffer PixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint row) {return uintBitsToFloat(constants.bits[row]);}
vec4 sample_material(texture2D image,sampler state,vec2 uv) {
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
vec3 normal_layer(vec2 encoded,float strength,float z_offset) {
    vec2 xy=encoded*c(254).y+c(255).z;
    float z=sqrt(abs(c(255).y-dot(xy,xy)-c(255).w));
    vec3 q=vec3(xy,z)*inversesqrt(abs(c(255).y));
    return strength*(q.x*r3.xyz+q.y*r4.xyz)+(c(255).y+(q.z+z_offset)*strength)*r5.xyz;
}
vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
void main() {
    // The first strength uses c255.z as its Z offset; the second subtracts
    // c255.y. Preserve both even when constants differ from the usual -1/+1.
    vec3 a=normal_layer(sample_material(t0,s0,r0.xy*c(1).x).xy,c(2).x,c(255).z);
    vec3 b=normal_layer(sample_material(t1,s1,r0.xy*c(1).y).xy,c(3).x,-c(255).y);
    vec3 n=a+sample_material(t2,s2,r0.xy*c(1).y).r*(b-a);
    vec3 mask=max(sample_material(t9,s9,r2.zw).rgb,vec3(c(254).x));
    vec3 light=c(207).rgb+n.x*c(208).rgb+n.y*c(209).rgb+n.z*c(210).rgb;
    light+=n.x*n.z*c(211).rgb+n.y*n.z*c(212).rgb+n.x*n.y*c(213).rgb;
    light+=(n.z*n.z*c(255).x-c(255).y)*c(214).rgb+(n.x*n.x-n.y*n.y)*c(255).y*c(215).rgb;
    float facing=dot(n,-c(177).xyz);
    light+=clamp(facing,0.0,1.0)*c(178).rgb*mask+sample_material(t8,s8,r2.xy).rgb;
    float specular=0.0;
    if(facing>0.0) {
        vec3 view=c(243).xyz-vec3(r3.w,r4.w,r5.w);
        float cosine=clamp(dot(n,safe_normalize(safe_normalize(view)-c(177).xyz)),0.0,1.0);
        specular=c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine));
    }
    vec4 base=sample_material(t3,s3,r0.zw*c(5).x)*c(4);
    vec4 overlay=sample_material(t5,s5,r1.xy*c(8).x)*c(7);
    float weight=overlay.a*sample_material(t7,s7,r1.xy*c(8).z).r*color.a;
    vec3 surface=base.rgb+weight*(overlay.rgb-base.rgb);
    vec3 specular_a=sample_material(t4,s4,r0.zw*c(5).y).rgb;
    vec3 specular_b=sample_material(t6,s6,r1.xy*c(8).y).rgb;
    vec3 highlight=specular*c(178).rgb*mask*(specular_a+weight*(specular_b-specular_a))*c(6).rgb;
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color=vec4(surface*light*color.rgb+highlight,base.a);
}
