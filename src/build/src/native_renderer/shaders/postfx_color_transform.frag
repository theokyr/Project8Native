#version 450
layout(set=0,binding=0) uniform texture2D source_texture;
layout(set=0,binding=1) uniform sampler source_sampler;
// m_ColorTransform0..2, uploaded every frame by the guest colour-correction
// pass (decomp 0x8233F880): total = tint·brightness·contrast·saturation·hue,
// taken by columns. Each vec4 holds one matrix row in xyz and that row's
// translation offset in w, so the program evaluates
// out.x = dot(row0.xyz,rgb) + row0.w (and the same for y/z). The captured
// archive constants reproduce the previously hardcoded matrix bit for bit.
layout(push_constant) uniform Constants { vec4 row0; vec4 row1; vec4 row2; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    vec3 source=texture(sampler2D(source_texture,source_sampler),varying_uv).rgb;
    precise vec3 graded=vec3(dot(constants.row0.xyz,source),dot(constants.row1.xyz,source),
                             dot(constants.row2.xyz,source))
        +vec3(constants.row0.w,constants.row1.w,constants.row2.w);
    output_color=vec4(graded,1.0);
}