#version 450
layout(location=0) in vec4 varying_color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform ColorRaster {uint alpha_enabled;float alpha_reference;} raster;
void main() {
    if(raster.alpha_enabled!=0u && !(varying_color.a>raster.alpha_reference))discard;
    output_color=varying_color;
}
