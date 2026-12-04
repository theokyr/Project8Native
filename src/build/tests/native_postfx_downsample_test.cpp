#include "native_renderer/postfx_capture_adapter.h"
#include "native_renderer/renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;
namespace {
ShaderArtifact shader(const char* path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"Downsample test shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Downsample test shader read");return s;
}
void put_float(uint8_t* p,float f) {
    const auto b=std::bit_cast<uint32_t>(f);for(unsigned i=0;i<4;++i)p[i]=b>>(24-8*i);
}
// Independent CPU oracle: sample in unnormalized source coordinates, using
// pixel-center mapping and clamp-to-edge. No shader instruction translation.
double sample(const TexturePacket& t,double x,double y,unsigned c,bool linear) {
    const auto at=[&](int sx,int sy) {
        sx=std::clamp(sx,0,int(t.width)-1);sy=std::clamp(sy,0,int(t.height)-1);
        return double(t.rgba[(size_t(sy)*t.width+sx)*4+c]);
    };
    if(!linear)return at(int(std::floor(x)),int(std::floor(y)));
    x-=.5;y-=.5;const int ix=int(std::floor(x)),iy=int(std::floor(y));const double fx=x-ix,fy=y-iy;
    return (at(ix,iy)*(1-fx)+at(ix+1,iy)*fx)*(1-fy)+(at(ix,iy+1)*(1-fx)+at(ix+1,iy+1)*fx)*fy;
}
int expected(const TexturePacket& t,uint32_t x,uint32_t y,uint32_t w,uint32_t h,
             unsigned c,bool linear,double weight,bool shifted) {
    double sum=0;
    for(int dy=0;dy<4;++dy)for(int dx=0;dx<4;++dx)
        sum+=sample(t,(double(x)+.5)*t.width/w+dx-(shifted?1.:1.5),
                      (double(y)+.5)*t.height/h+dy-(shifted?1.:1.5),c,linear);
    return std::clamp(int(std::lround(sum*weight)),0,255);
}
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=3)throw Error(ErrorCode::invalid_input,"Expected downsample shader pair");
    const auto vs=shader(argv[1]),ps=shader(argv[2]);unsigned cases=0,failed=0;
    constexpr uint32_t shapes[][4]={{1040,584,260,146},{260,146,65,36},{65,36,32,32},{32,32,8,8},{8,8,2,2}};
    for(uint32_t index=0;index<5;++index)for(bool linear:{false,true})for(float weight:{1.f/16,1.f/32}) {
        const auto& s=shapes[index];TexturePacket t;t.width=s[0];t.height=s[1];t.row_bytes=t.width*4;
        t.min_filter=t.mag_filter=linear?TexturePacket::Filter::linear:TexturePacket::Filter::nearest;
        t.address_u=t.address_v=TexturePacket::Address::clamp;
        t.rgba.resize(size_t(t.row_bytes)*t.height);
        for(uint32_t y=0;y<t.height;++y)for(uint32_t x=0;x<t.width;++x)for(unsigned c=0;c<4;++c)
            t.rgba[(size_t(y)*t.width+x)*4+c]=c==3?255:(x*(19+c*7)+y*(53-c*11)+(x^y)*11)%192;
        PostfxCapture capture;capture.frame=7;capture.order=10;capture.exposure_prefix_index=index;
        capture.vertex_shader_hash=0x11215C54F02E6FF6ull;capture.pixel_shader_hash=0xFE4C9B95A407AD0Aull;
        capture.raster.color_mask=15;capture.textures={t};capture.pixel_constants[255]=std::array<uint32_t,4>{std::bit_cast<uint32_t>(weight),0,0,0};
        const float v[3][6]={{-.5f,-.5f,1,1,0,0},{float(s[2])-.5f,-.5f,1,1,1,0},{-.5f,float(s[3])-.5f,1,1,0,1}};
        for(unsigned i=0;i<3;++i)for(unsigned j=0;j<6;++j)put_float(capture.guest_vertices.data()+i*24+j*4,v[i][j]);
        const auto p=adapt_postfx_capture(std::move(capture),vs,ps);RenderSession session;
        const auto image=session.render_postfx_stage(p,false,true);unsigned maximum=0,shifted_difference=0;
        bool ok=image.rgba.size()==size_t(s[2])*s[3]*4 && session.completed_submissions()==1;
        for(uint32_t y=0;ok && y<s[3];++y)for(uint32_t x=0;x<s[2];++x)for(unsigned c=0;c<4;++c) {
            const int reference=expected(t,x,y,s[2],s[3],c,linear,weight,false);
            maximum=std::max(maximum,unsigned(std::abs(int(image.rgba[(size_t(y)*s[2]+x)*4+c])-reference)));
            shifted_difference+=std::abs(expected(t,x,y,s[2],s[3],c,linear,weight,true)-reference)>1;
        }
        ok=ok && maximum<=1 && shifted_difference>0;++cases;failed+=!ok;
        std::cout<<"postfx downsample: prefix="<<index<<" linear="<<linear<<" weight="<<weight
            <<" max_error="<<maximum<<" shifted_control_channels="<<shifted_difference<<" passed="<<ok<<'\n';
    }
    std::cout<<"postfx downsample GPU cases="<<cases<<" failures="<<failed<<'\n';return failed?1:0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
