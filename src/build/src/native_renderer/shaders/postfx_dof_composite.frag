#version 450
layout(set=0,binding=0) uniform texture2D depth_texture;
layout(set=0,binding=1) uniform sampler depth_sampler;
layout(set=0,binding=2) uniform texture2D color_texture;
layout(set=0,binding=3) uniform sampler color_sampler;
layout(push_constant) uniform Constants { vec4 depth_row; vec4 params; } constants;
layout(location=0) in vec2 varying_uv;
layout(location=0) out vec4 output_color;
void main() {
    // Single-pass DoF composite, program 0x1A446F06C114E88C (frame2257
    // order1694 ucode, disassembled in decomp-transfer-plan.md T7):
    //   r1.rgb = tfetch tf1.rgb (blurred low-res copy, binding 2)
    //   r0.x   = tfetch tf0.r  (resolved depth R32F, binding 0)
    //   r0.x   = rcp(depth.r*c53.z + c53.w)
    //   r0.y   = r0.x - c54.w;  r0.x = rcp(c54.z)
    //   amount = sat(r0.y*r0.x);  alpha = c54.y*amount
    //   oC0    = (r1.rgb, alpha)
    // Push layout matches the adapter's packet order {c53, c54}:
    // depth_row = c53 (inv-projection z/w), params = c54 (y=strength,
    // z=range divisor, w=offset). The guest never reads c52/c53.x/c255 here;
    // those lanes belong to the other composite program (0xC2E9B6D9E8798D7B).
    // The guest draws this program with alpha test (GREATER, reference 0) and
    // depth writes on; amount==0 produces alpha==0, whose blend and discard
    // outcomes are identical (destination kept), so the packet drops both and
    // stays byte-equal while avoiding the depth-attachment plumbing.
    precise float depth=texture(sampler2D(depth_texture,depth_sampler),varying_uv).r;
    precise float projected=depth*constants.depth_row.z+constants.depth_row.w;
    precise float reciprocal=1.0/projected;
    precise float offset=reciprocal-constants.params.w;
    precise float divisor=1.0/constants.params.z;
    precise float amount=clamp(offset*divisor,0.0,1.0);
    precise float alpha=constants.params.y*amount;
    vec3 source=texture(sampler2D(color_texture,color_sampler),varying_uv).rgb;
    output_color=vec4(source,alpha);
}
