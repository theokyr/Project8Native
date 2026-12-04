// Authored lowering of the 24A7 reflection material family. The wrappers select
// seven, eight or eleven asset bindings; cube lookup is always fetch slot 3.
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform textureCube texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=10) uniform texture2D texture5; layout(set=0,binding=11) uniform sampler sampler5;
layout(set=0,binding=12) uniform texture2D texture6; layout(set=0,binding=13) uniform sampler sampler6;
#if REFLECTION_TEXTURES >= 8
layout(set=0,binding=14) uniform texture2D texture7; layout(set=0,binding=15) uniform sampler sampler7;
#endif
#if REFLECTION_TEXTURES >= 10
layout(set=0,binding=16) uniform texture2D texture8; layout(set=0,binding=17) uniform sampler sampler8;
layout(set=0,binding=18) uniform texture2D texture9; layout(set=0,binding=19) uniform sampler sampler9;
#endif
#if REFLECTION_TEXTURES == 11
layout(set=0,binding=20) uniform texture2D texture10; layout(set=0,binding=21) uniform sampler sampler10;
#endif
layout(set=0,binding=32,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
#if defined(REFLECTION_3BE1_RASTER) || defined(REFLECTION_C3C0_RASTER) || defined(REFLECTION_883D_RASTER)
layout(push_constant) uniform MaterialRaster {
    vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;
    uint alpha_enabled;uint alpha_compare;float alpha_reference;
} raster;
#endif
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6; layout(location=7) in vec4 r7;
// Only wrappers with a verified guest centroid color contract opt in.
#ifdef REFLECTION_CENTROID_COLOR
layout(location=10) centroid in vec4 color;
#else
layout(location=10) in vec4 color;
#endif
layout(location=0) out vec4 output_color;
vec4 c(uint i) { return uintBitsToFloat(constants.bits[i]); }
// Match the pinned SDK's subtexel ambiguity correction, including cube faces.
const float fetch_rounding=1.5/1024.0;
#define SAMPLE2D(slot,uv) texture(sampler2D(texture##slot,sampler##slot),(uv)+vec2(fetch_rounding)/vec2(textureSize(texture##slot,0)))
vec3 safe_normalize(vec3 v) {
    float squared=dot(v,v);
    return squared==0.0?vec3(0.0):v*inversesqrt(squared);
}
float source_power(float x,float exponent) {
    return exponent==0.0?1.0:exp2(exponent*log2(x));
}
vec3 reflection_normal(vec2 sample_xy,vec3 binormal,vec3 tangent,float scale,float offset,float zero,float strength) {
    vec2 xy=sample_xy*scale+offset;
    float inv=inversesqrt(abs(c(255).y));
    float z=sqrt(abs(c(255).y-dot(xy,xy)-zero));
    return xy.x*inv*strength*binormal+xy.y*inv*strength*tangent+
        (c(255).y+(z*inv-c(255).y)*strength)*r5.xyz;
}
vec3 reflection_direction(vec3 direction,float center) {
    vec3 a=abs(direction);vec2 st;float major;int face;
    // Owner CUBE ties select Z, then Y, then X. Its two-dimensional result
    // is rescaled and offset before TFETCH; preserve the live center constant.
    if(a.z>=a.x && a.z>=a.y) {
        major=a.z;face=direction.z<0.0?5:4;
        st=vec2(direction.z<0.0?-direction.x:direction.x,-direction.y);
    } else if(a.y>=a.x) {
        major=a.y;face=direction.y<0.0?3:2;
        st=vec2(direction.x,direction.y<0.0?-direction.z:direction.z);
    } else {
        major=a.x;face=direction.x<0.0?1:0;
        st=vec2(direction.x<0.0?direction.z:-direction.z,-direction.y);
    }
    st=major==0.0?vec2(0.0):st/(2.0*major);
    st=2.0*(st+center+vec2(fetch_rounding)/vec2(textureSize(texture3,0)))-3.0;
    if(face==0)return vec3(1.0,-st.y,-st.x);
    if(face==1)return vec3(-1.0,-st.y,st.x);
    if(face==2)return vec3(st.x,1.0,st.y);
    if(face==3)return vec3(st.x,-1.0,-st.y);
    if(face==4)return vec3(st.x,-st.y,1.0);
    return vec3(-st.x,-st.y,-1.0);
}
vec3 reflection_lighting(vec3 n,vec3 mask) {
    vec3 light=c(207).rgb+n.x*c(208).rgb+n.y*c(209).rgb+n.z*c(210).rgb;
    light+=n.x*n.z*c(211).rgb+n.y*n.z*c(212).rgb+n.x*n.y*c(213).rgb;
    light+=(n.z*n.z*c(255).x-c(255).y)*c(214).rgb;
    light+=(n.x*n.x-n.y*n.y)*c(255).y*c(215).rgb;
    return light+clamp(dot(n,-c(177).xyz),0.0,1.0)*c(178).rgb*mask;
}
void main() {
    vec4 base=SAMPLE2D(0,r0.xy*c(2).x)*c(1);
    vec3 detail=SAMPLE2D(2,r0.xy*c(2).z).rgb;
    vec2 normal_xy=SAMPLE2D(1,r0.xy*c(2).y).xy;
    vec3 primary_normal;vec3 n;vec4 layer;float weight=0.0;
    vec3 mask;vec3 additive;float center;float reflection_mask;
    float strength;float fresnel_scale;float fresnel_power;vec3 specular_tint;
#if REFLECTION_TEXTURES == 11
    primary_normal=reflection_normal(normal_xy,r3.xyz,r4.xyz,c(254).z,c(255).w,c(254).y,c(4).x);
    layer=SAMPLE2D(5,r1.xy*c(6).x)*c(5);
    weight=layer.a*SAMPLE2D(8,r1.zw).r*color.a;
    vec3 second_normal=reflection_normal(SAMPLE2D(6,r1.xy*c(6).y).xy,r6.xyz,r7.xyz,c(254).z,c(255).w,c(254).y,1.0);
    n=primary_normal+weight*(second_normal-primary_normal);
    detail+=weight*(SAMPLE2D(7,r1.xy*c(6).z).rgb-detail);
    mask=max(SAMPLE2D(10,r2.zw).rgb,vec3(c(254).x));additive=SAMPLE2D(9,r2.xy).rgb;
    center=c(255).z;reflection_mask=SAMPLE2D(4,r0.zw).r;
    strength=c(4).y;fresnel_scale=c(4).z;fresnel_power=c(4).w;specular_tint=c(3).rgb;
#elif REFLECTION_TEXTURES == 10
    primary_normal=reflection_normal(normal_xy,r3.xyz,r4.xyz,c(254).z,c(255).w,c(254).y,c(4).x);
    layer=SAMPLE2D(4,r1.zw*c(6).x)*c(5);
    weight=layer.a*SAMPLE2D(7,r1.xy).r*color.a;
    vec3 second_normal=reflection_normal(SAMPLE2D(5,r1.zw*c(6).y).xy,r6.xyz,r7.xyz,c(254).z,c(255).w,c(254).y,1.0);
    n=primary_normal+weight*(second_normal-primary_normal);
    detail+=weight*(SAMPLE2D(6,r1.zw*c(6).z).rgb-detail);
    mask=max(SAMPLE2D(9,r2.zw).rgb,vec3(c(254).x));additive=SAMPLE2D(8,r2.xy).rgb;
    center=c(255).z;reflection_mask=layer.a;
    strength=c(4).y;fresnel_scale=c(4).z;fresnel_power=c(4).w;specular_tint=c(3).rgb;
#elif REFLECTION_TEXTURES == 8
    primary_normal=reflection_normal(normal_xy,r3.xyz,r4.xyz,c(254).x,c(254).y,c(254).z,c(3).x);
    layer=SAMPLE2D(4,r1.zw*c(10).x)*c(9);
    weight=layer.a*SAMPLE2D(5,r1.zw*c(10).y).r;
    n=primary_normal+weight*(r5.xyz-primary_normal);
    mask=max(SAMPLE2D(7,r2.zw).rgb,vec3(c(255).z));additive=SAMPLE2D(6,r2.xy).rgb;
    center=c(255).w;reflection_mask=c(255).y+(detail.r-c(255).y)*c(8).x;
    strength=c(5).x;fresnel_scale=c(6).x;fresnel_power=c(7).x;specular_tint=c(4).rgb;
#else
#ifdef REFLECTION_EFA6
    primary_normal=reflection_normal(normal_xy,r3.xyz,r4.xyz,c(254).x,c(254).y,c(255).x,c(4).x);
#else
    primary_normal=reflection_normal(normal_xy,r3.xyz,r4.xyz,c(254).x,c(254).y,c(254).z,c(4).x);
#endif
    n=primary_normal;
    mask=max(SAMPLE2D(6,r2.zw).rgb,vec3(c(255).z));additive=SAMPLE2D(5,r2.xy).rgb;
    center=c(255).w;reflection_mask=SAMPLE2D(4,r0.zw).r;
    strength=c(4).y;fresnel_scale=c(4).z;fresnel_power=c(4).w;specular_tint=c(3).rgb;
#endif
    vec3 view=safe_normalize(c(243).xyz-vec3(r3.w,r4.w,r5.w));
    float specular=0.0;
    if(dot(n,-c(177).xyz)>0.0)
        specular=source_power(clamp(dot(n,safe_normalize(view-c(177).xyz)),0.0,1.0),c(0).x);
#ifdef REFLECTION_EFA6
    float secondary_specular=0.0;
    if(dot(n,-c(179).xyz)>0.0)
        secondary_specular=source_power(clamp(dot(n,safe_normalize(view-c(179).xyz)),0.0,1.0),c(0).x);
    vec3 highlight=(specular*c(178).rgb+secondary_specular*c(180).rgb)*mask*detail;
    vec3 diffuse=2.0*additive*mask*color.rgb;
#else
    vec3 highlight=specular*c(178).rgb*mask*detail;
    vec3 diffuse=(reflection_lighting(n,mask)+additive)*color.rgb;
#endif
    float fresnel=clamp(c(255).y-fresnel_scale*source_power(abs(dot(view,n)),fresnel_power),0.0,1.0);
    // The lookup keeps the primary normal even when lighting uses a blend.
    vec3 reflected=2.0*dot(view,primary_normal)*primary_normal-view;
    vec3 environment=texture(samplerCube(texture3,sampler3),reflection_direction(reflected,center)).rgb*c(1).rgb;
    float amount=reflection_mask*fresnel*strength;
    vec3 surface=diffuse*(base.rgb+amount*(environment*fresnel-base.rgb))+highlight*specular_tint;
    float alpha=base.a*(c(255).y-reflection_mask+fresnel);
#if REFLECTION_TEXTURES >= 10
    surface+=weight*(diffuse*layer.rgb+highlight*c(7).rgb-surface);
    alpha+=weight;
#elif REFLECTION_TEXTURES == 8
    surface+=weight*(diffuse*layer.rgb-surface);
    alpha=base.a*color.a*(c(255).y-reflection_mask+fresnel)+weight;
#endif
#if defined(REFLECTION_3BE1_RASTER) || defined(REFLECTION_C3C0_RASTER) || defined(REFLECTION_883D_RASTER)
    // The source shader exports unclamped alpha; its draw's ordered alpha
    // test rejects both color and depth after that value has been computed.
    if(raster.alpha_enabled!=0u && !(alpha>raster.alpha_reference)) discard;
#endif
    output_color=vec4(surface,alpha);
}
