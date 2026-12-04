#include "native_renderer/native_scene_mark_gate.h"
#include <cstdlib>
#include <iostream>
#include <limits>
using namespace thps::native_renderer;
int main(){
    if(native_scene_frame_after_mark(1110)!=1112)return EXIT_FAILURE;
    if(native_scene_frame_after_mark(std::numeric_limits<uint64_t>::max()-1)!=std::numeric_limits<uint64_t>::max())return EXIT_FAILURE;
    if(native_scene_frame_after_mark(std::numeric_limits<uint64_t>::max())!=std::numeric_limits<uint64_t>::max())return EXIT_FAILURE;
    if(native_scene_frame_after_mark_floor(1110,0)!=1112)return EXIT_FAILURE;
    if(native_scene_frame_after_mark_floor(1110,1111)!=1112)return EXIT_FAILURE;
    if(native_scene_frame_after_mark_floor(1110,1200)!=1200)return EXIT_FAILURE;
    if(native_scene_frame_after_mark_floor(std::numeric_limits<uint64_t>::max(),1200)!=std::numeric_limits<uint64_t>::max())return EXIT_FAILURE;
    if(native_scene_pair_delayed_boundary(1498,10)!=1508)return EXIT_FAILURE;
    if(native_scene_frame_after_mark(native_scene_pair_delayed_boundary(1498,10))!=1510)return EXIT_FAILURE;
    if(native_scene_pair_delayed_boundary(1498,121)!=1618)return EXIT_FAILURE;
    if(native_scene_pair_delayed_boundary(std::numeric_limits<uint64_t>::max()-1,10)!=std::numeric_limits<uint64_t>::max())return EXIT_FAILURE;
    if(!native_scene_boundary_closes_prior_frame(true,true,1136,1135,true,false))return EXIT_FAILURE;
    if(native_scene_boundary_closes_prior_frame(false,true,1136,1135,true,false))return EXIT_FAILURE;
    if(native_scene_boundary_closes_prior_frame(true,false,1136,1135,true,false))return EXIT_FAILURE;
    if(native_scene_boundary_closes_prior_frame(true,true,1135,1135,true,false))return EXIT_FAILURE;
    if(native_scene_boundary_closes_prior_frame(true,true,1136,1135,false,false))return EXIT_FAILURE;
    if(native_scene_boundary_closes_prior_frame(true,true,1136,1135,true,true))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,0x01ff,6,true,1))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0x0C9C861F0B07F49Bull,0xDD13F86BD7D13E4Cull,0x003f,6,true,1))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0xEF0E19B166E9EA75ull,0xD58BE2A06833FAE1ull,0x000f,6,true,1,"d58b"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x0C9C861F0B07F49Bull,0xDD13F86BD7D13E4Cull,0x003f,6,true,1,"d58b"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xEF0E19B166E9EA75ull,0xD58BE2A06833FAE1ull,0x000f,6,true,1,"v1700"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xEF0E19B166E9EA75ull,0xD58BE2A06833FAE1ull,0x0007,6,true,1,"d58b"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xEF0E19B166E9EA75ull,0xD58BE2A06833FAE1ull,0x000f,6,true,1,"unknown"))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0x117ED964325D72C4ull,0x227EEA26D1AC808Dull,0x000f,6,true,1,"227e"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x117ED964325D72C4ull,0x227EEA26D1AC808Dull,0x0007,6,true,1,"227e"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x117ED964325D72C4ull,0x227EEA26D1AC808Dull,0x000f,6,true,1,"v1700"))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0xA67094102B3B810Aull,0x9F781E6360A65514ull,0x01ff,6,true,1,"9f78"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xA67094102B3B810Aull,0x9F781E6360A65514ull,0x000f,6,true,1,"9f78"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xA67094102B3B810Aull,0x9F781E6360A65514ull,0x01ff,6,true,1,"227e"))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0x65D8783091AD4366ull,0x0AF2B9D7B734C549ull,0x003f,6,true,1,"0af2"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x65D8783091AD4366ull,0x0AF2B9D7B734C549ull,0x000f,6,true,1,"0af2"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x65D8783091AD4366ull,0x0AF2B9D7B734C549ull,0x003f,6,true,1,"9f78"))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0x1B0C072A3A86CE60ull,0xBAD1922EB0997980ull,0x00ff,6,true,1,"bad1"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x1B0C072A3A86CE60ull,0xBAD1922EB0997980ull,0x003f,6,true,1,"bad1"))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0x24A752FF1236C93Eull,0xEFA6F49617EB0165ull,0x007f,6,true,1,"efa6"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x24A752FF1236C93Eull,0xEFA6F49617EB0165ull,0x007e,6,true,1,"efa6"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x24A752FF1236C93Eull,0x318B598C9CCBAA80ull,0x007f,6,true,1,"efa6"))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0x42FB43A9CF72C756ull,0xA182991C9EEE2B83ull,0,6,true,1,"42fb214",214))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x42FB43A9CF72C756ull,0xA182991C9EEE2B83ull,0,6,true,1,"42fb214",241))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x42FB43A9CF72C756ull,0xA182991C9EEE2B83ull,1,6,true,1,"42fb214",214))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x42FB43A9CF72C756ull,0xA182991C9EEE2B83ull,0,6,true,1,"efa6",214))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,0x003f,6,true,1,"f114",112))return EXIT_FAILURE;
    if(!native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x000f,6,true,1,"f660",9))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x000f,6,true,1,"f660",12))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x0007,6,true,1,"f660",9))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x000f,6,true,2,"f660",9))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x000f,6,false,1,"f660",9))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x000f,5,true,1,"f660",9))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,0x000f,6,true,1,"f114",9))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,0x003f,6,true,1,"f114",111))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,0x001f,6,true,1,"f114",112))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,0x003f,6,true,1,"v1700",112))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0x1B0C072A3A86CE60ull,0xBAD1922EB0997980ull,0x00ff,6,true,1,"0af2"))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xE12F4482848FA2F0ull,0x14893C4D08619BECull,0x01ff,6,true,1))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,0x003f,6,true,1))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,0x01ff,6,false,1))return EXIT_FAILURE;
    if(native_scene_pair_triggers_capture(0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,0x01ff,6,true,2))return EXIT_FAILURE;
    NativeScenePairPoseJoin pose_join;
    // Retained V1993: F114 orders1238..1259, first A564/83ED order1415.
    // The exact earlier source pair must survive until that frame qualifies.
    if(pose_join.Observe(1245,true,false))return EXIT_FAILURE;
    if(pose_join.Observe(1245,false,false))return EXIT_FAILURE;
    if(!pose_join.Observe(1245,false,true))return EXIT_FAILURE;
    if(pose_join.Observe(1245,true,true))return EXIT_FAILURE;
    // The F660 order remains supported: witness first, target later.
    if(pose_join.Observe(1246,false,true))return EXIT_FAILURE;
    if(!pose_join.Observe(1246,true,true))return EXIT_FAILURE;
    // Missing or drifting poses cannot reuse a prior frame's exact pair.
    if(pose_join.Observe(1247,true,false))return EXIT_FAILURE;
    if(pose_join.Observe(1248,false,true))return EXIT_FAILURE;
    if(pose_join.Observe(1248,true,false))return EXIT_FAILURE;
    if(!pose_join.Observe(1248,false,true))return EXIT_FAILURE;
    // Revoked watches and counter regressions do not retain an old match.
    if(pose_join.Observe(1249,true,false))return EXIT_FAILURE;
    pose_join.Reset();
    if(pose_join.Observe(1249,false,true))return EXIT_FAILURE;
    if(pose_join.Observe(1249,true,false))return EXIT_FAILURE;
    if(pose_join.Observe(1200,false,true))return EXIT_FAILURE;
    if(pose_join.Observe(0,true,true))return EXIT_FAILURE;
    std::cout<<"native_scene_mark_gate_test: ok\n";
}
