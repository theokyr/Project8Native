#include "native_renderer/spirv_image_binding.h"
#include "native_renderer/renderer.h"
#include <iostream>
#include <vector>
using namespace thps::native_renderer;
int main(){try {
    // Authored declaration-only fixtures; full shader validity is checked by
    // the offline toolchain, while this test exercises image binding admission.
    std::vector<uint32_t> code={0x07230203,0x10000,0,20,0,
        4u<<16|71,4,33,12,4u<<16|71,4,34,0,
        9u<<16|25,2,1,1,0,0,0,1,0,
        4u<<16|32,3,0,2,4u<<16|59,3,4,0};
    unsigned checks=0;
    const auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("SPIR-V image binding check");};
    const auto rejects=[&](auto v){bool rejected=false;try{spirv_image_multisampled(v,0,12);}catch(const Error&){rejected=true;}check(rejected);};
    check(spirv_image_multisampled(code,0,12)==false);
    check(!spirv_image_multisampled(code,0,14));check(!spirv_image_multisampled(code,1,12));
    auto ms=code;ms[19]=1;check(spirv_image_multisampled(ms,0,12)==true);
    for(size_t n=0;n<5;++n)rejects(std::vector<uint32_t>(code.begin(),code.begin()+n));
    for(size_t n=1;n<4;++n){auto v=code;v.resize(v.size()-n);rejects(v);}
    auto v=code;v[19]=2;rejects(v);v=code;v[18]=1;{const auto arrayed=spirv_sampled_image(v,0,12);check(arrayed && arrayed->arrayed && !arrayed->cube);}   // a 2D array: the translator's shapev=code;v[16]=2;rejects(v);
    v=code;v[20]=2;rejects(v);v=code;v[5]=0;rejects(v);v=code;v[28]=1;rejects(v);
    v=code;v.insert(v.end(),{4u<<16|71,4,33,12});rejects(v);
    v=code;v.insert(v.end(),{4u<<16|71,5,33,12,4u<<16|71,5,34,0,4u<<16|59,3,5,0});check(spirv_sampled_image(v,0,12).has_value());   // aliases of one descriptor
    v=code;v[25]=6;v.insert(v.end(),{3u<<16|27,6,2});check(spirv_image_multisampled(v,0,12)==false);
    v=code;v[16]=3;const auto cube=spirv_sampled_image(v,0,12);
    check(cube && cube->cube && !cube->multisampled);rejects(v); // shadow wrapper remains 2D
    v[19]=1;bool bad_cube=false;try{spirv_sampled_image(v,0,12);}catch(const Error&){bad_cube=true;}check(bad_cube);
    v=code;v[16]=3;v[18]=1;bad_cube=false;try{spirv_sampled_image(v,0,12);}catch(const Error&){bad_cube=true;}check(bad_cube);
    // native_first_sight_lean bit 1: the shared whole-program scan answers every question as the per-binding scan does, an error included.
    {
        spirv_shared_scan_setting()=true;
        const auto same=[&](const std::vector<uint32_t>& program,uint64_t digest) {
            for(uint32_t set=0;set<2;++set)for(uint32_t binding:{0u,12u,14u}) {
                std::optional<SpirvSampledImage> scanned,shared;bool scan_threw=false,shared_threw=false;
                try{scanned=spirv_sampled_image(program,set,binding);}catch(const Error&){scan_threw=true;}
                try{shared=spirv_sampled_image(program,set,binding,digest);}catch(const Error&){shared_threw=true;}
                check(scan_threw==shared_threw);
                if(!scan_threw)check(scanned.has_value()==shared.has_value() && (!scanned || (scanned->cube==shared->cube &&
                    scanned->multisampled==shared->multisampled && scanned->arrayed==shared->arrayed)));
            }
        };
        uint64_t digest=0x5100;
        std::vector<std::vector<uint32_t>> programs{code,ms};
        auto p=code;p[16]=3;programs.push_back(p);
        p[19]=1;programs.push_back(p);
        p=code;p[19]=2;programs.push_back(p);
        p=code;p[25]=6;p.insert(p.end(),{3u<<16|27,6,2});programs.push_back(p);
        p=code;p.insert(p.end(),{4u<<16|71,5,33,12,4u<<16|71,5,34,0,4u<<16|59,3,5,0});programs.push_back(p);
        p=code;p.insert(p.end(),{4u<<16|71,4,33,12});programs.push_back(p);
        p=code;p.resize(p.size()-2);programs.push_back(p);
        // A second variable at another binding of set 1 (its pointer is the first's): both bindings answer as the per-binding scan answers.
        p=code;p[3]=30;p.insert(p.end(),{4u<<16|71,7,33,14,4u<<16|71,7,34,1,4u<<16|59,3,7,0});programs.push_back(p);
        for(const auto& program:programs) {same(program,++digest);same(program,digest);}   // the second pass answers from the memos
        spirv_shared_scan_setting()=false;
    }
    std::cout<<"Native image binding checks="<<checks<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
