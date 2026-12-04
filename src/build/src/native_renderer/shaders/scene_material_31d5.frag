#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=20,std430) readonly buffer Constants{uvec4 bits[];} constants;
layout(push_constant) uniform MaterialRaster{
 vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;
 uint alpha_enabled;uint alpha_compare;float alpha_reference;
} raster;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;
layout(location=2) in vec4 r2;layout(location=3) in vec4 r3;
layout(location=4) in vec4 normal;layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
void main(){
 // Exact 0C9C/31D5 source: four independent UV pairs and base RGBA tint.
 vec4 base=texture(sampler2D(t0,s0),r0.zw)*c(0);
 float opacity=texture(sampler2D(t1,s1),r1.xy).r;
 vec3 diffuse=texture(sampler2D(t2,s2),r2.zw).rgb;
 vec3 directional_mask=max(texture(sampler2D(t3,s3),r3.xy).rgb,vec3(c(255).z));
 // The source exports the interpolated normal without renormalizing it.
 // Its rotating register lanes cancel into this RGB ambient polynomial.
 vec3 n=normal.xyz;
 precise vec3 ambient=n.x*c(208).xyz+c(207).xyz;
 ambient=n.y*c(209).xyz+ambient;
 ambient=n.z*c(210).xyz+ambient;
 ambient=(n.x*c(211).xyz)*n.z+ambient;
 ambient=(n.y*c(212).xyz)*n.z+ambient;
 ambient=(n.x*c(213).xyz)*n.y+ambient;
 precise vec3 squares=(n.zyx*c(255).xyy)*n.zyx;
 ambient=(squares.x-c(255).y)*c(214).xyz+ambient;
 ambient=(squares.z-squares.y)*c(215).xyz+ambient;
 float sun=clamp(dot(n.zxy,-c(177).zxy),0,1);
 precise vec3 light=(sun*c(178).xyz)*directional_mask+ambient;
 light=light+diffuse;
 // t1 controls alpha only; t2 is additive diffuse, not an RGB layer weight.
 float alpha=(base.a*opacity)*color.a;
 if(raster.alpha_enabled!=0u && !(alpha>raster.alpha_reference)) discard;
 output_color=vec4((base.rgb*color.rgb)*light,alpha);
}
