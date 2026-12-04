#version 450
layout(location=0) in vec4 position;layout(location=1) in uint packed_color;
layout(location=2) in vec2 uv0;layout(location=3) in vec2 uv1;layout(location=4) in vec2 uv2;
layout(location=5) in vec2 uv3;layout(location=6) in vec2 uv4;
// The retained 148-byte material layout packs the last UV pair across
// locations 7/8, followed by the normal and world position.
layout(location=7) in vec3 uv5_uv6x;layout(location=8) in vec3 uv6y_normal01;
layout(location=9) in vec4 normal2_world;
layout(location=0) out vec4 r0;layout(location=1) out vec4 r1;layout(location=2) out vec4 r2;
layout(location=3) out vec4 r3;layout(location=4) out vec4 r4;layout(location=5) out vec4 r5;
layout(location=6) out vec4 r6;layout(location=7) out vec4 r7;layout(location=8) out vec4 r8;
void main(){
 gl_Position=vec4(position.x,-position.y,position.z,position.w);
 r0=vec4(uv0,uv1);r1=vec4(uv2,uv3);r2=vec4(uv4,uv5_uv6x.xy);
 r3=vec4(uv5_uv6x.z,uv6y_normal01.x,0,0);
 r4=vec4(uv6y_normal01.yz,normal2_world.x,0);r5=vec4(normal2_world.yzw,0);
 r6=vec4(0);r7=vec4(0);r8=unpackUnorm4x8(packed_color);
}
