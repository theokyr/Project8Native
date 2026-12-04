#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3;layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4;layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5;layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6;layout(set=0,binding=13) uniform sampler sampler6;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;layout(location=7) in vec4 r7;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
void main() {
    // The source program has seven independent fetches. Its register swizzles
    // reverse one another at export; sampled RGB channels stay in RGB order.
    vec4 base=texture(sampler2D(texture0,sampler0),r0.xy*c(2).x)*c(1);
    vec3 surface0=texture(sampler2D(texture1,sampler1),r0.xy*c(2).z).rgb;
    vec4 control=texture(sampler2D(texture2,sampler2),r0.zw*c(5).x);
    vec3 surface1=texture(sampler2D(texture3,sampler3),r0.zw*c(5).z).rgb;
    float weight=texture(sampler2D(texture4,sampler4),r1.xy).x;
    vec3 diffuse=texture(sampler2D(texture5,sampler5),r2.xy).rgb;
    vec3 mask_tex=texture(sampler2D(texture6,sampler6),r2.zw).rgb;
    vec3 mask=max(mask_tex,vec3(c(255).x));

    float blend=((c(4).w*control.a)*weight)*r7.w;
    vec3 surface=surface0+blend*(surface1-surface0);
    vec3 normal=r3.xyz;
    vec3 view=normalize(c(243).xyz-r4.xyz);
    vec3 specular=vec3(0.0);
    if(dot(normal,-c(177).xyz)>0.0) {
        float cosine=clamp(dot(normalize(view-c(177).xyz),normal),0.0,1.0);
        specular+=(c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine)))*c(178).xyz;
    }
    if(dot(normal,-c(179).xyz)>0.0) {
        float cosine=clamp(dot(normalize(view-c(179).xyz),normal),0.0,1.0);
        specular+=(c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine)))*c(180).xyz;
    }
    vec3 material=(mask_tex+diffuse)*mask*r7.xyz;
    vec3 highlight=specular*mask*surface;
    vec3 primary=material*base.rgb+highlight*c(3).xyz;
    vec3 secondary=material*(c(4).xyz*control.rgb)+highlight*c(6).xyz;
    output_color=vec4(primary+blend*(secondary-primary),base.a);
}
