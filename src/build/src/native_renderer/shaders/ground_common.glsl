#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
#ifdef GROUND_T3_CUBE
layout(set=0,binding=6) uniform textureCube t3;layout(set=0,binding=7) uniform sampler s3;
#else
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
#endif
layout(set=0,binding=8) uniform texture2D t4;layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5;layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=12) uniform texture2D t6;layout(set=0,binding=13) uniform sampler s6;
layout(set=0,binding=14) uniform texture2D t7;layout(set=0,binding=15) uniform sampler s7;
layout(set=0,binding=16) uniform texture2D t8;layout(set=0,binding=17) uniform sampler s8;
layout(set=0,binding=18) uniform texture2D t9;layout(set=0,binding=19) uniform sampler s9;
layout(set=0,binding=20) uniform texture2D t10;layout(set=0,binding=21) uniform sampler s10;
layout(set=0,binding=28) uniform texture2D shadow_texture0;
layout(set=0,binding=30) uniform texture2D shadow_texture1;
layout(set=0,binding=32,std430) readonly buffer GroundConstants {uvec4 bits[];} constants;
layout(push_constant) uniform GroundRaster {uint alpha_enabled;float alpha_reference;} raster;
layout(location=0) in vec4 uv01;layout(location=1) in vec4 uv23;layout(location=2) in vec4 uv45;
layout(location=3) in vec4 binormal_position;layout(location=4) in vec4 tangent_position;layout(location=5) in vec4 normal_position;
layout(location=6) in vec3 second_binormal;layout(location=7) in vec3 second_tangent;
layout(location=8) in vec3 shadow0;layout(location=9) in vec3 shadow1;layout(location=10) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint row){return uintBitsToFloat(constants.bits[row]);}
vec3 reconstruct_normal(vec2 sample_xy,float scale,float offset,float one,float zero,vec3 b,vec3 t) {
    vec2 xy=sample_xy*scale+offset;
    float z=sqrt(abs(one-dot(xy,xy)-zero));
    return inversesqrt(abs(one-zero))*(xy.x*b+xy.y*t+z*normal_position.xyz);
}
float shadow_depth(texture2D target,ivec2 pixel) {
    ivec2 p=clamp(pixel,ivec2(0),textureSize(target,0)-1);
    return texelFetch(target,p,0).r;
}
float shadow_visibility(texture2D target,vec3 projected,float extent,float offset) {
    vec2 texel=projected.xy*extent+offset;ivec2 base=ivec2(floor(texel));vec2 weight=fract(texel);
    vec4 depth=vec4(shadow_depth(target,base),shadow_depth(target,base+ivec2(1,0)),
                    shadow_depth(target,base+ivec2(0,1)),shadow_depth(target,base+ivec2(1,1)));
    vec4 visible=vec4(lessThanEqual(vec4(projected.z),depth));
    return mix(mix(visible.x,visible.y,weight.x),mix(visible.z,visible.w,weight.x),weight.y);
}
// Recovered common lighting of 9BCF/0A18/7F96. Layer weights and the assembled
// normal remain unclamped; normalizing here changes the title's material ALU.
void ground_lighting(vec3 n,vec3 lightmap,vec3 shadow_mask,float one,float quadratic,
                     float texel_offset,float mask_floor,out vec3 material,out vec3 highlight) {
    vec3 position=vec3(binormal_position.w,tangent_position.w,normal_position.w);
    vec3 view=c(243).xyz-position;float distance=length(view);
    float fade=clamp((distance-c(141).z)/(c(141).w-c(141).z),0.0,1.0);
    fade=fade*fade*(quadratic-2.0*fade);
    bool first=shadow0.x>0.0 && shadow0.y>0.0 && all(lessThan(shadow0,vec3(one)));
    float shadow=first?shadow_visibility(shadow_texture0,shadow0,c(143).x,texel_offset):
                       shadow_visibility(shadow_texture1,shadow1,c(143).y,texel_offset);
    vec3 mask=max(min(shadow+fade,one)*shadow_mask,vec3(mask_floor));
    float facing=dot(n,-c(177).xyz);
    vec3 ambient=c(207).xyz+n.x*c(208).xyz+n.y*c(209).xyz+n.z*c(210).xyz;
    ambient+=n.x*n.z*c(211).xyz+n.y*n.z*c(212).xyz+n.x*n.y*c(213).xyz;
    ambient+=(n.z*n.z*quadratic-one)*c(214).xyz+(n.x*n.x-n.y*n.y)*c(215).xyz;
    material=(ambient+clamp(facing,0.0,1.0)*c(178).xyz*mask+lightmap)*color.rgb;
    float specular=0.0;
    if(facing>0.0) {
        // Source reciprocal multiplication keeps zero directions finite.
        vec3 halfway=(distance>0.0?view/distance:vec3(0.0))-c(177).xyz;
        halfway=any(notEqual(halfway,vec3(0.0)))?normalize(halfway):vec3(0.0);
        specular=exp2(c(0).x*log2(clamp(dot(n,halfway),0.0,1.0)));
    }
    highlight=specular*c(178).xyz*mask;
}
void finish_ground(vec4 result) {
    if(raster.alpha_enabled!=0u && !(result.a>raster.alpha_reference))discard;
    output_color=result;
}
