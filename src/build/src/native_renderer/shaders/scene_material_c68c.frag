#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0;layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1;layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2;layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform textureCube texture3;layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=20,std430) readonly buffer MaterialConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 r4;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MainRaster {uint alpha_enabled;float alpha_reference;} raster;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
uint control(uint i){return constants.bits[256u+i/4u][i%4u];}
vec3 safe_normalize(vec3 v){float q=dot(v,v);return q==0.0?vec3(0.0):v*inversesqrt(q);}
float source_power(float x,float exponent){return exponent==0.0?1.0:exp2(exponent*log2(x));}
vec4 sample2d(texture2D image,sampler state,vec2 uv){
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
vec3 cube_direction(vec3 direction) {
    vec3 a=abs(direction);vec2 st;float major;int face;
    if(a.z>=a.x&&a.z>=a.y){major=a.z;face=direction.z<0.0?5:4;st=vec2(direction.z<0.0?-direction.x:direction.x,-direction.y);}
    else if(a.y>=a.x){major=a.y;face=direction.y<0.0?3:2;st=vec2(direction.x,direction.y<0.0?-direction.z:direction.z);}
    else {major=a.x;face=direction.x<0.0?1:0;st=vec2(direction.x<0.0?direction.z:-direction.z,-direction.y);}
    st=major==0.0?vec2(0.0):st/(2.0*major);
    st=2.0*(st+c(255).zz+vec2(1.5/1024.0)/vec2(textureSize(texture3,0)))-3.0;
    if(face==0)return vec3(1.0,-st.y,-st.x);if(face==1)return vec3(-1.0,-st.y,st.x);
    if(face==2)return vec3(st.x,1.0,st.y);if(face==3)return vec3(st.x,-1.0,-st.y);
    if(face==4)return vec3(st.x,-st.y,1.0);return vec3(-st.x,-st.y,-1.0);
}
vec3 environment(vec3 direction){return texture(samplerCube(texture3,sampler3),cube_direction(direction)).rgb;}
void main() {
    vec3 animated=sample2d(texture2,sampler2,r0.zw).xzy*c(255).x+c(255).w;
    vec4 offset=vec4(c(8).xy,c(6).xy)*c(155).x;
    offset=animated.yxzx*c(9).x+offset.xywz;
    vec4 coordinates=offset+r0.xyyx;
    vec4 normal_samples=vec4(sample2d(texture0,sampler0,coordinates.wz).xy,
                             sample2d(texture1,sampler1,coordinates.xy).xy);
    normal_samples=normal_samples.zwxy*c(255).x+c(255).w;
    vec2 squared=vec2(dot(normal_samples.xy,normal_samples.xy),dot(normal_samples.zw,normal_samples.zw));
    vec2 z=sqrt(abs(vec2(c(254).x)-squared-vec2(c(255).y)));
    vec2 inv=inversesqrt(abs(squared.yx));
    vec3 local=vec3(normal_samples.yx*inv*c(5).x+normal_samples.wz*inv*c(7).x+c(255).y,
                    z.x*inv.y*c(5).x+z.y*inv.x*c(7).x+c(255).x-c(5).x-c(7).x);
    local=safe_normalize(local);
    vec3 binormal=safe_normalize(r1.xyz),tangent=safe_normalize(r2.xyz),base_normal=safe_normalize(r3.xyz);
    vec3 normal=local.x*binormal+local.y*tangent+local.z*base_normal;
    vec3 eye=safe_normalize(c(243).xyz-vec3(r1.w,r2.w,r3.w));
    float facing=dot(eye,normal);float diffuse_facing=clamp(facing,0.0,1.0);
    vec3 reflected=2.0*facing*normal-eye;
    float k=c(254).x-c(13).x*c(13).x*(c(254).x-facing*facing);
    float eta=k>=0.0?c(13).x:0.0;
    vec3 refracted=-eta*eye-(sqrt(abs(k*float(k>=0.0)))-eta*facing)*normal;
    float fresnel=c(254).x-c(11).x*source_power(abs(facing),c(12).x);
    vec3 env=mix(environment(refracted),environment(reflected),fresnel);
    float light_index=float(-abs(r4.x)>c(255).y);vec3 highlight=vec3(light_index);
    uint loop_count=control(39u)&255u;
    for(uint iteration=0u;iteration<loop_count;++iteration) {
        float fallback=float(-abs(light_index)>c(255).y);vec3 light_color;vec3 light_direction;
        if(light_index==0.0){light_color=c(178).rgb;light_direction=-c(177).rgb;}
        else if(light_index==c(254).x){light_color=c(180).rgb;light_direction=-c(179).rgb;}
        else if(light_index==c(255).x){light_color=c(182).rgb;light_direction=-c(181).rgb;}
        else {light_color=vec3(fallback);light_direction=vec3(fallback);}
        float specular=0.0;
        if(dot(normal,light_direction)>0.0)
            specular=source_power(clamp(dot(normal,safe_normalize(eye+light_direction)),0.0,1.0),c(0).x);
        light_index+=c(254).x;highlight+=light_color*specular;
    }
    vec3 surface=mix(c(2).rgb,c(3).rgb,diffuse_facing)+highlight*c(4).rgb;
    vec4 color=vec4(mix(surface,env,c(10).x),c(1).x*fresnel*r4.w);
    if(raster.alpha_enabled!=0u&&!(color.a>raster.alpha_reference))discard;
    output_color=color;
}
