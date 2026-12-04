#include "title_gamma.h"
#include "renderer.h"
#include <algorithm>

namespace thps::native_renderer {
std::array<uint32_t,256> copy_title_gamma(uint32_t address,ReadUiBytes read,void* context) {
    std::array<uint8_t,1536> source{};
    if(!address || !read || uint64_t(address)+source.size()>uint64_t(UINT32_MAX)+1)
        throw Error(ErrorCode::invalid_input,"Title gamma source bounds");
    bool copied=false;
    try {copied=read(context,address,source.data(),source.size());}
    catch(...) {throw Error(ErrorCode::invalid_input,"Title gamma reader threw");}
    if(!copied)throw Error(ErrorCode::invalid_input,"Title gamma source unavailable");
    std::array<uint32_t,256> ramp{};
    for(size_t i=0;i<ramp.size();++i) for(size_t channel=0;channel<3;++channel) {
        const auto offset=channel*512+i*2;
        const auto value=(uint32_t(source[offset])<<8)|source[offset+1];
        ramp[i]|=(value>>6)<<((2-channel)*10);
    }
    return ramp;
}
uint64_t TitleGammaState::begin() {
    ramp_.reset();
    auto free=std::find(active_.begin(),active_.end(),0);
    if(failed_ || free==active_.end() || sequence_==UINT64_MAX) {
        failed_=true;
        throw Error(ErrorCode::backpressure,"Title gamma update budget");
    }
    overlap_=std::any_of(active_.begin(),active_.end(),[](auto v){return v!=0;});
    *free=++sequence_;return sequence_;
}
void TitleGammaState::complete(uint64_t token,std::optional<TitleGammaRamp> ramp) {
    const auto found=std::find(active_.begin(),active_.end(),token);
    if(!token || found==active_.end()) {
        ramp_.reset();failed_=true;
        throw Error(ErrorCode::invalid_input,"Title gamma update identity");
    }
    *found=0;
    if(failed_ || overlap_ || std::any_of(active_.begin(),active_.end(),[](auto v){return v!=0;}))return;
    ramp_=std::move(ramp);
}
}
