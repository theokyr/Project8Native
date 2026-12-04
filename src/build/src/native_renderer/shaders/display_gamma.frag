#version 450
#extension GL_EXT_samplerless_texture_functions : require
// The display gamma the title uploads (823C50B8): each channel through its own 256-entry ramp, as the console's display hardware
// (and the emulated presenter's DC LUT) applies it to the whole frame.
layout(set=0,binding=0) uniform texture2D frame;
layout(set=0,binding=1) uniform texture2D ramp;   // 256x1, R16G16B16A16_UNORM: R, G and B ramps in their channels
layout(location=0) out vec4 color;
void main() {
    const vec4 c=texelFetch(frame,ivec2(gl_FragCoord.xy),0);
    const ivec3 i=ivec3(clamp(c.rgb*255.0+0.5,vec3(0.0),vec3(255.0)));
    color=vec4(texelFetch(ramp,ivec2(i.r,0),0).r,texelFetch(ramp,ivec2(i.g,0),0).g,texelFetch(ramp,ivec2(i.b,0),0).b,c.a);
}
