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
layout(location=0) in vec4 r0;
layout(location=1) in vec4 r1;
layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;
layout(location=4) in vec4 r4;
layout(location=5) in vec4 r5;
layout(location=8) centroid in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }

void main() {
    // Keep the four fetch routes and output swizzles of the retained 289A program.
    vec3 additive = texture(sampler2D(t2,s2),r1.zw).xyz;
    vec2 encoded = texture(sampler2D(t0,s0),r0.xy).xy;
    vec3 mask = max(texture(sampler2D(t3,s3),r2.xy).xyz,vec3(c(254).x));
    vec4 base = texture(sampler2D(t1,s1),r0.zw);
    vec3 base_lit = (base.xyz*c(0).xyz).zxy*color.zxy;

    vec2 normal_xy = encoded*c(254).y+c(255).w;
    float normal_z = sqrt(abs(c(255).y-dot(normal_xy,normal_xy)-c(255).z));
    float scale = inversesqrt(abs(c(255).y));
    vec2 tangent_xy = normal_xy.yx*scale;
    vec3 mixed = tangent_xy.x*r4.zyx;
    mixed = tangent_xy.y*r3.xzy+mixed.zxy;
    // The basis writes X/Y/W, then lighting consumes those three lanes.
    vec3 axes = (normal_z*scale)*r5.yzx+mixed.zyx;
    float nx=axes.x, ny=axes.y, nz=axes.z;

    vec3 c213 = nz*c(213).xyz;
    vec3 c212 = nx*c(212).xyz;
    vec3 squares = vec3(ny,nx,nz)*c(255).xyy;
    vec3 lighting = nz*c(208).zxy+c(207).zxy;
    float facing=clamp(dot(vec3(ny,nz,nx),-c(177).zxy),0.0,1.0);
    vec3 directional=facing*c(178).xyz;
    lighting=nx*c(209).yzx+lighting.zxy;
    squares*=vec3(ny,nx,nz);
    float square_z=squares.x-c(255).y;
    float square_xy=squares.z-squares.y;
    lighting=ny*c(210).xyz+lighting.zxy;
    lighting=vec3(c(211).z*ny,c(211).x*ny,c(211).y*ny)*nz+lighting.zxy;
    lighting=c212.yzx*ny+lighting.zxy;
    lighting=c213*nx+lighting.zxy;
    lighting=square_z*c(214).zxy+lighting.zxy;
    lighting=square_xy*c(215).yzx+lighting.zxy;
    lighting=directional*mask+lighting.zxy;
    // The last vector add rotates both lighting and additive texels back to RGB.
    output_color=vec4(base_lit.yzx*(lighting+additive),c(0).w*base.w);
}
