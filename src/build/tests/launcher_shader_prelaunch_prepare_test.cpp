#include "shader_prelaunch_prepare.h"
#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc,char** argv){
  using thps::launcher::PrepareShaderSelection;
  // Root-only opt-in driver for real prelaunch preparation. No game, compiler
  // discovery, remote access, or player loop exists in this executable.
  if(argc!=1){
    if(argc!=8||std::string(argv[1])!="--prepare"||std::string(argv[7])!="--trust-pinned-worker")return 2;
    const auto result=PrepareShaderSelection(argv[2],argv[3],argv[4],argv[5],argv[6],true);
    // These output fields are fixed statuses or validated lower-hex digests.
    std::cout<<"{\"status\":\""<<result.status<<"\",\"request_sha256\":\""<<result.request_sha256
      <<"\",\"activation_sha256\":\""<<result.activation_sha256<<"\",\"pack_sha256\":\""
      <<result.pack_sha256<<"\"}\n";
    if(!result.error.empty())std::cerr<<result.error.substr(0,160)<<'\n';
    return result.status=="selected"?0:result.status=="commit_uncertain"?3:1;
  }
  auto check=[](bool value){if(!value){std::cerr<<"preparation rejection fixture failed\n";std::exit(1);}};
  const std::string pin(64,'a');
  auto r=PrepareShaderSelection("/not-opened/recipe",pin,"/not-created/work","/not-opened/store",pin,false);
  check(r.status=="rejected"&&r.error=="explicit pinned worker trust required"&&r.game_args.empty());
  for(const std::string invalid:{"","ABC"}){
    r=PrepareShaderSelection("/not-opened/recipe",invalid,"/not-created/work","/not-opened/store",pin,true);
    check(r.status=="rejected"&&r.error=="invalid external recipe/request pin");
    r=PrepareShaderSelection("/not-opened/recipe",pin,"/not-created/work","/not-opened/store",invalid,true);
    check(r.status=="rejected"&&r.error=="invalid external recipe/request pin");
  }
  r=PrepareShaderSelection("relative",pin,"/not-created/work","/not-opened/store",pin,true);
  check(r.status=="rejected"&&r.error=="canonical absolute path required");
  r=PrepareShaderSelection("/not-opened/recipe",pin,"/not-created/work","/",pin,true);
  check(r.status=="rejected"&&r.error=="canonical absolute path required");
  return 0;
}
