#version 450
layout(constant_id=0) const bool alpha_test_enabled=false;
layout(set=0,binding=0) uniform texture2D scene_depth;
layout(set=0,binding=1) uniform sampler scene_sampler;
layout(push_constant) uniform FogConstants {
    vec4 c0, c152, c153, c255;
    float alpha_reference;
} pc;
layout(location=0) centroid in vec4 varying_o0;
layout(location=1) centroid in vec4 varying_o1;
layout(location=0) out vec4 output_color;
void main() {
    precise vec2 uv=floor(abs(gl_FragCoord.xy))*pc.c153.zw;
    vec2 size=vec2(textureSize(sampler2D(scene_depth,scene_sampler),0));
    precise vec2 biased_uv=uv+vec2(0.00146484375)/size;
    vec2 grad_x=dFdxCoarse(biased_uv);
    vec2 grad_y=dFdyCoarse(biased_uv);
    float depth=textureGrad(sampler2D(scene_depth,scene_sampler),biased_uv,grad_x,grad_y).r;
    precise float denominator=depth*pc.c152.z+pc.c152.w+pc.c255.x;
    precise float reciprocal=1.0/denominator;
    precise float amount=reciprocal*pc.c0.x;
    precise float inverse_distance=1.0/pc.c153.y;
    float alpha=clamp(amount*inverse_distance,0.0,1.0);
    if(alpha_test_enabled && !(alpha>pc.alpha_reference))discard;
    precise vec3 color=varying_o1.rgb*pc.c255.y+varying_o0.rgb;
    output_color=vec4(color,alpha);
}
