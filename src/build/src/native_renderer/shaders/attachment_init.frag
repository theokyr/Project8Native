#version 450
layout(set=0,binding=0,std430) readonly buffer Initial { uvec2 values[]; } initial;
layout(push_constant) uniform Shape { uint width; uint height; uint samples; uint sample_index; } shape;
layout(location=0) out vec4 color;
void main() {
    uvec2 pixel=uvec2(gl_FragCoord.xy);
    uint i=(pixel.y*shape.width+pixel.x)*shape.samples+shape.sample_index;
    color=unpackUnorm4x8(initial.values[i].x);
    gl_FragDepth=uintBitsToFloat(initial.values[i].y);
    gl_SampleMask[0]=int(1u<<shape.sample_index);
}
