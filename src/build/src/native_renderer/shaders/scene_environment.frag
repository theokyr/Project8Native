#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(location=0) in vec4 color;layout(location=1) in vec2 uv0;layout(location=2) in vec2 uv1;layout(location=3) in vec2 uv2;
layout(location=0) out vec4 output_color;
void main(){vec4 a=texture(sampler2D(texture0,sampler0),uv0);vec4 b=texture(sampler2D(texture1,sampler1),uv1);vec4 c=texture(sampler2D(texture2,sampler2),uv2);output_color=vec4(a.rgb*b.rgb*c.rgb*color.rgb,a.a*color.a);}
