#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2DMS depth_samples;
layout(location=0) out float resolved_depth;
layout(push_constant) uniform ResolveMode {uint depth_mode;} mode;
void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    if(mode.depth_mode!=0u) {
        // The guest's sample-zero fog transfer matches Vulkan sample one at
        // coverage edges. The saved-frame GPU oracle checks this mapping.
        int sample_index=mode.depth_mode==2u?1:0;
        float depth=texelFetch(depth_samples,pixel,sample_index).r;
        // Match Xenia's k_24_8 loader exactly. Dividing the integer by
        // 16777215 in float rounds many values differently.
        uint packed=uint(roundEven(depth*16777215.0));
        resolved_depth=float(packed+(packed>>23u))*(1.0/16777216.0);
        return;
    }
    resolved_depth=min(texelFetch(depth_samples,pixel,0).r,
                       texelFetch(depth_samples,pixel,1).r);
}
