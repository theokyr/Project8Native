#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;
layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;
layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;
layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;
layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=20,std430) readonly buffer Constants { uvec4 bits[]; } constants;
layout(location=0) in vec4 uv;
layout(location=2) in vec4 layer_uv;
layout(location=3) in vec4 normal_input;
layout(location=4) in vec4 position_input;
layout(location=7) centroid in vec4 vertex_color;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }

void main() {
    vec2 detail_uv=uv.xy*c(2).z;
    vec2 base_uv=uv.xy*c(2).x;
    vec3 detail=texture(sampler2D(t1,s1),detail_uv).xzy;
    vec3 diffuse=texture(sampler2D(t2,s2),layer_uv.xy).yxz;
    vec3 mask=texture(sampler2D(t3,s3),layer_uv.zw).xyz;
    vec4 base=texture(sampler2D(t0,s0),base_uv).yxzw*c(1).yxzw;
    // This family consumes the interpolated normal without renormalizing it.
    vec3 n=normal_input.xyz;

    vec3 cross213=n.x*c(213).zyx;
    vec3 cross212=n.y*c(212).xyz;
    float facing_unclamped=dot(n.zxy,-c(177).zxy);
    vec3 eye_delta=c(243).xyz-position_input.xyz;
    vec3 squares=vec3(n.z,n.y,n.x)*c(255).xyy;
    vec3 light=n.x*c(208).xyz+c(207).xyz;
    mask=max(mask.zxy,vec3(c(255).z));
    light=n.y*c(209).zxy+light.zxy;
    squares=vec3(squares.x*n.z,squares.y*n.y,squares.z*n.x);
    float eye_scale=inversesqrt(abs(dot(eye_delta.zxy,eye_delta.zxy)));
    vec3 directional=clamp(facing_unclamped,0.0,1.0)*c(178).xyz;
    float square_xy=squares.z-squares.y;
    light=n.z*c(210).yzx+light.zxy;
    light=(n.x*c(211).xyz)*n.z+light.zxy;
    vec3 view_delta=eye_delta.yzx*eye_scale-c(177).yzx;
    float view_scale=inversesqrt(abs(dot(view_delta.yzx,view_delta.yzx)));
    light=cross212.zxy*n.z+light.zxy;
    light=cross213.yxz*n.y+light.zxy;
    float square_z=squares.x-c(255).y;
    vec3 view=view_delta.yxz*view_scale;
    light=square_z*c(214).xyz+light.zxy;
    light=square_xy*c(215).zxy+light.zxy;
    // The mask gates the directional term, not the whole light polynomial.
    light=directional.yxz*mask.zyx+light.zyx;

    float highlight=0.0;
    // The retained specular path runs only for front-facing fragments.
    if(facing_unclamped>0.0) {
        float cosine=clamp(dot(view.xzy,n.zxy),0.0,1.0);
        highlight=exp2(c(0).x*log2(cosine));
    }
    vec3 spec=highlight*c(178).xyz;
    spec=spec.zxy*mask;
    vec3 lit=(light+diffuse)*vertex_color.yxz;
    vec3 secondary=spec.yxz*detail;
    secondary=secondary.xzy*c(3).xyz;
    vec3 result=lit*base.xyz+secondary.yxz;
    output_color=max(vec4(result.yxz,base.w),vec4(0.0));
}
