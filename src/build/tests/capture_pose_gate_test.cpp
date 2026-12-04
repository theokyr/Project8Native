#include "native_renderer/capture_pose_gate.h"
#include <cstdlib>
#include <iostream>
#include <limits>
using namespace thps::native_renderer;
namespace {
const std::array<float,3> target={1.f,2.f,3.f},camera={4.f,5.f,6.f};
const std::array<float,9> basis={1,0,0,0,1,0,0,0,1};
CapturePoseSample sample(uint64_t frame) {
    CapturePoseSample out;out.frame=frame;out.camera=camera;
    for(size_t matrix=0;matrix<3;++matrix)for(size_t lane=0;lane<4;++lane)
        out.vertex_constants[matrix*16+lane*5]=1.f;
    for(size_t lane=0;lane<3;++lane)out.vertex_constants[12+lane]=target[lane];
    return out;
}
void fill(CapturePoseGate& gate,uint64_t first) {
    for(uint64_t frame=first;frame<first+8;++frame)gate.Observe(sample(frame));
}
bool check(bool condition,const char* name) {
    if(!condition)std::cerr<<"FAIL "<<name<<'\n';
    return condition;
}
}
int main() {
    if(!check(!CaptureSceneWitnessRecent(0,0)&&!CaptureSceneWitnessRecent(0,100)&&
              CaptureSceneWitnessRecent(100,100)&&CaptureSceneWitnessRecent(100,102)&&
              !CaptureSceneWitnessRecent(100,103)&&!CaptureSceneWitnessRecent(100,99),
              "scene witness freshness"))return EXIT_FAILURE;
    CapturePoseGate gate;
    if(!check(!gate.ready(),"default disabled")||!gate.Reset(target,camera,basis))return EXIT_FAILURE;
    for(uint64_t i=1;i<=7;++i) {
        gate.Observe(sample(i));
        if(!check(!gate.ready(),"less than eight frames"))return EXIT_FAILURE;
    }
    for(int i=0;i<30;++i)gate.Observe(sample(7));
    if(!check(!gate.ready()&&gate.streak()==7,"duplicate draw callbacks"))return EXIT_FAILURE;
    gate.Observe(sample(8));
    if(!check(gate.ready(),"eight matching consecutive frames"))return EXIT_FAILURE;
    auto changed=sample(9);changed.camera[0]+=0.01f;gate.Observe(changed);
    if(!check(!gate.ready()&&gate.streak()==1,"camera motion restarts cohort"))return EXIT_FAILURE;
    fill(gate,10);
    changed=sample(18);changed.vertex_constants[32]+=0.01f;gate.Observe(changed);
    if(!check(!gate.ready(),"projection drift revokes ready"))return EXIT_FAILURE;
    fill(gate,19);
    changed=sample(27);changed.vertex_constants[16]+=0.01f;gate.Observe(changed);
    if(!check(!gate.ready(),"world transform drift revokes ready"))return EXIT_FAILURE;
    fill(gate,28);
    changed=sample(36);changed.vertex_constants[0]=-1.f;gate.Observe(changed);
    if(!check(!gate.ready()&&gate.streak()==0,"same position wrong heading"))return EXIT_FAILURE;
    fill(gate,37);
    changed=sample(45);changed.vertex_constants[12]+=0.06f;gate.Observe(changed);
    if(!check(!gate.ready()&&gate.streak()==0,"position outside target"))return EXIT_FAILURE;
    changed=sample(46);changed.vertex_constants[12]+=0.04f;changed.vertex_constants[14]+=0.04f;gate.Observe(changed);
    if(!check(gate.streak()==0,"position tolerance is distance"))return EXIT_FAILURE;
    fill(gate,47);gate.AdvanceFrame(56);
    if(!check(!gate.ready(),"entire missing witness frame"))return EXIT_FAILURE;
    fill(gate,57);gate.Invalidate(65);
    if(!check(!gate.ready(),"constant read failure"))return EXIT_FAILURE;
    fill(gate,66);changed=sample(74);changed.camera[2]=std::numeric_limits<float>::quiet_NaN();gate.Observe(changed);
    if(!check(!gate.ready()&&gate.streak()==0,"nonfinite sample"))return EXIT_FAILURE;
    fill(gate,75);gate.Observe(sample(1));
    if(!check(!gate.ready()&&gate.streak()==1,"frame counter regression"))return EXIT_FAILURE;
    gate.Reset(target,camera,basis);
    for(uint64_t i=1;i<30;++i) {
        changed=sample(i);changed.vertex_constants[32]+=float(i)*0.00011f;gate.Observe(changed);
        if(!check(!gate.ready(),"cumulative drift cannot pass fixed anchor"))return EXIT_FAILURE;
    }
    auto invalid_basis=basis;invalid_basis[0]=0;
    if(!check(!gate.Reset(target,camera,invalid_basis)&&!gate.ready(),"zero reference row"))return EXIT_FAILURE;
    auto invalid_camera=camera;invalid_camera[0]=std::numeric_limits<float>::infinity();
    if(!check(!gate.Reset(target,invalid_camera,basis),"nonfinite reference"))return EXIT_FAILURE;
    gate.Reset(target,camera,basis);fill(gate,100);gate.Reset(target,camera,basis);
    if(!check(!gate.ready()&&gate.streak()==0,"new warp clears prior readiness"))return EXIT_FAILURE;
    CapturePoseGate capture;
    if(!check(capture.AllowsCapture(0)&&capture.AllowsCapture(900),
              "legacy unconfigured capture is unchanged"))return EXIT_FAILURE;
    capture.Reset(target,camera,basis);
    if(!check(!capture.AllowsCapture(1),"configured capture needs qualification"))return EXIT_FAILURE;
    fill(capture,1);
    if(!check(capture.AllowsCapture(8)&&!capture.AllowsCapture(7)&&!capture.AllowsCapture(9),
              "capture requires the exact witnessed frame"))return EXIT_FAILURE;
    capture.AdvanceFrame(9);
    if(!check(capture.ready()&&!capture.AllowsCapture(9),
              "prior ready bit cannot arm before current witness"))return EXIT_FAILURE;
    capture.Observe(sample(9));
    if(!check(capture.AllowsCapture(9),"current stable witness permits arm"))return EXIT_FAILURE;
    changed=sample(10);changed.camera[0]+=.01f;capture.Observe(changed);
    if(!check(!capture.AllowsCapture(10),"drift after an input mark prevents later arm"))return EXIT_FAILURE;
    fill(capture,11);capture.AdvanceFrame(20);
    if(!check(!capture.AllowsCapture(20),"missing witness frames prevent later arm"))return EXIT_FAILURE;
    capture.Disable();
    if(!check(capture.AllowsCapture(21),"disabled pose restores legacy policy"))return EXIT_FAILURE;
    std::cout<<"capture_pose_gate_test: ok\n";
}
