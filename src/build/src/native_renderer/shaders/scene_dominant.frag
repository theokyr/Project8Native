#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(location=0) in vec4 color;layout(location=1) in vec2 uv0;layout(location=2) in vec2 uv1;layout(location=3) in vec2 uv2;
layout(location=0) out vec4 output_color;
void main(){vec4 a=texture(sampler2D(texture0,sampler0),uv0);vec3 b=texture(sampler2D(texture1,sampler1),uv1).rgb;vec3 c=max(texture(sampler2D(texture2,sampler2),uv2).rgb,vec3(0));output_color=vec4(2.0*a.rgb*b*c*color.rgb,a.a*color.a);}
