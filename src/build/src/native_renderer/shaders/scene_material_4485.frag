#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform textureCube t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4;layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5;layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=12) uniform texture2D t6;layout(set=0,binding=13) uniform sampler s6;
layout(set=0,binding=14) uniform texture2D t7;layout(set=0,binding=15) uniform sampler s7;
layout(set=0,binding=16) uniform texture2D t8;layout(set=0,binding=17) uniform sampler s8;
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 uv01;layout(location=1) in vec4 uv23;layout(location=2) in vec4 uv45;
layout(location=3) in vec4 binormal_world_x;layout(location=4) in vec4 tangent_world_y;
layout(location=5) in vec4 normal_world_z;layout(location=8) in vec4 vertex_color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
// Exact 4485 source uses c255.z for the quadratic SH term and c255.w for
// the light-mask floor applied below. Other material families use a different
// c255 layout, so this expression must not use their shared lighting helper.
vec3 material_diffuse_lighting(vec3 n, vec3 directional_mask) {
    vec3 light = c(207).rgb + n.x * c(208).rgb;
    light += n.y * c(209).rgb + n.z * c(210).rgb;
    light += n.x * n.z * c(211).rgb;
    light += n.y * n.z * c(212).rgb;
    light += n.x * n.y * c(213).rgb;
    light += (n.z * n.z * c(255).z - c(255).y) * c(214).rgb;
    light += (n.x * n.x - n.y * n.y) * c(255).y * c(215).rgb;
    float facing = clamp(dot(n, -c(177).xyz), 0.0, 1.0);
    return light + facing * c(178).rgb * directional_mask;
}

vec4 sample2d(texture2D image,sampler state,vec2 uv){
    return texture(sampler2D(image,state),uv+vec2(1.5/1024.0)/vec2(textureSize(image,0)));
}
vec3 safe_normalize(vec3 v){float q=dot(v,v);return q==0.0?vec3(0.0):v*inversesqrt(q);}
float source_power(float x,float exponent){return exponent==0.0?1.0:exp2(exponent*log2(x));}
vec3 cube_direction(vec3 direction){
    vec3 a=abs(direction);vec2 st;float major;int face;
    if(a.z>=a.x&&a.z>=a.y){major=a.z;face=direction.z<0.0?5:4;st=vec2(direction.z<0.0?-direction.x:direction.x,-direction.y);}
    else if(a.y>=a.x){major=a.y;face=direction.y<0.0?3:2;st=vec2(direction.x,direction.y<0.0?-direction.z:direction.z);}
    else {major=a.x;face=direction.x<0.0?1:0;st=vec2(direction.x<0.0?direction.z:-direction.z,-direction.y);}
    st=major==0.0?vec2(0.0):st/(2.0*major);
    st=2.0*(st+c(254).yy+vec2(1.5/1024.0)/vec2(textureSize(t3,0)))-3.0;
    if(face==0)return vec3(1.0,-st.y,-st.x);if(face==1)return vec3(-1.0,-st.y,st.x);
    if(face==2)return vec3(st.x,1.0,st.y);if(face==3)return vec3(st.x,-1.0,-st.y);
    if(face==4)return vec3(st.x,-st.y,1.0);return vec3(-st.x,-st.y,-1.0);
}
void main(){
    vec4 base=sample2d(t0,s0,uv01.xy*c(2).x);
    vec2 packed=sample2d(t1,s1,uv01.xy*c(2).y).xy*c(254).x+c(254).z;
    vec3 detail=sample2d(t2,s2,uv01.xy*c(2).z).rgb;
    float base_mask=sample2d(t4,s4,uv01.zw).r;
    vec4 layer=sample2d(t5,s5,uv23.xy*c(6).x);
    float layer_mask=sample2d(t6,s6,uv23.zw).r;
    vec3 additive=sample2d(t7,s7,uv45.xy).rgb;
    vec3 light_mask=max(sample2d(t8,s8,uv45.zw).rgb,vec3(c(255).w));

    vec3 view=safe_normalize(c(243).xyz-vec3(binormal_world_x.w,tangent_world_y.w,normal_world_z.w));
    // Reconstruct the normal-map Z component before applying normal strength.
    float normal_q=dot(packed,packed)+c(255).x;
    float normal_z_squared=c(255).y-normal_q;
    float normal_z=sqrt(abs(normal_z_squared));
    float normal_inverse_length=inversesqrt(abs(normal_z_squared+normal_q));
    vec2 local=packed*normal_inverse_length;
    float normal_z_weight=c(255).y+c(4).x*(normal_z*normal_inverse_length-c(255).y);
    vec3 surface_normal=normal_world_z.xyz*normal_z_weight
        +c(4).x*(local.x*binormal_world_x.xyz+local.y*tangent_world_y.xyz);
    float layer_weight=c(5).w*max(layer.a,0.0)*layer_mask*vertex_color.a;
    vec3 lit_normal=mix(surface_normal,normal_world_z.xyz,layer_weight);
    vec3 lighting=(material_diffuse_lighting(lit_normal,light_mask)+additive)*vertex_color.rgb;
    float specular=0.0;
    if(dot(lit_normal,-c(177).xyz)>0.0){
        float facing=clamp(dot(lit_normal,safe_normalize(view-c(177).xyz)),0.0,1.0);
        specular=source_power(facing,c(0).x);
    }
    vec3 highlight=specular*c(178).rgb*light_mask*detail*c(3).rgb;

    vec3 reflected=reflect(-view,surface_normal);
    vec3 cube=texture(samplerCube(t3,s3),cube_direction(reflected)).rgb;
    // Reflection uses the surface normal; Fresnel uses the layer-blended normal.
    float fresnel=clamp(c(255).y-source_power(abs(dot(view,lit_normal)),c(4).w)*c(4).z,0.0,1.0);
    vec3 base_tint=base.rgb*c(1).rgb;
    float reflection_weight=base_mask*fresnel*c(4).y;
    vec3 reflected_base=base_tint+reflection_weight*(cube*c(1).rgb*fresnel-base_tint);
    vec3 primary=reflected_base*lighting+highlight;
    vec3 secondary=layer.rgb*c(5).rgb*lighting;
    float alpha=c(1).w*max(base.a,0.0)*(c(255).y-base_mask+fresnel)+layer_weight;
    output_color=vec4(primary+layer_weight*(secondary-primary),alpha);
}
