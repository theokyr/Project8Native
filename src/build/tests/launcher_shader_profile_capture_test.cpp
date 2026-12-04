#include "shader_profile_capture.h"
#include <cstdlib>
#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#if defined(__linux__)
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

int main(){
  using thps::launcher::CaptureShaderProfile;
  auto check=[](bool value){if(!value){std::cerr<<"capture rejection fixture failed\n";std::exit(1);}};
  // Rejection-only fixtures never create children, read licensed data or use GPU.
  const std::string pin(64,'a');
  for(unsigned timeout:{0u,121u,4294967295u}){
    auto r=CaptureShaderProfile("/not-opened/request",pin,"/not-created/output",timeout,true);
    check(!r.qualified&&r.status=="failed"&&r.error=="capture timeout outside bounds");
  }
  for(const std::string value:{"", "abcd", "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}){
    auto r=CaptureShaderProfile("/not-opened/request",value,"/not-created/output",45,true);
    check(!r.qualified&&r.error=="invalid external capture request hash");
  }
  auto r=CaptureShaderProfile("/not-opened/request",pin,"/not-created/output",45,false);
  check(!r.qualified&&r.error=="explicit immutable native bundle trust required");
  auto relative=CaptureShaderProfile("request",pin,"/not-created/output",45,true);
  check(!relative.qualified&&!relative.error.empty());
#if defined(__linux__)
  std::string pattern="/tmp/native-capture-rejection-XXXXXX";
  const char* created=mkdtemp(pattern.data());check(created!=nullptr);
  const std::filesystem::path root=created,path=root/"request.json",output=root/"output";
  auto write=[&](std::string_view raw){
    std::ofstream stream(path,std::ios::binary|std::ios::trunc);
    stream.write(raw.data(),raw.size());stream.close();check(!stream.fail());
    check(chmod(path.c_str(),0600)==0);
  };
  auto reject=[&](std::string_view hash,std::string_view error){
    const auto result=CaptureShaderProfile(path,hash,output,1,true);
    check(!result.qualified&&result.error==error&&result.result_sha256.empty());
    check(!std::filesystem::exists(output));
  };
  // Independent hashlib vectors exercise SHA padding and the 64KiB read
  // boundary through the actual public preflight, never a child/test bypass.
  for(const auto& [size,hash]:std::vector<std::pair<std::size_t,std::string>>{
    {0,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
    {55,"d5e285683cd4efc02d021a5c62014694958901005d6f71e89e0989fac77e4072"},
    {56,"04c26261370ee7541549d16dee320c723e3fd14671e66a099afe0a377c16888e"},
    {63,"75220b47218278e656f2013bb8f0c455a25eaf01e86c64924e9d48d89776d6f2"},
    {64,"7ce100971f64e7001e8fe5a51973ecdfe1ced42befe7ee8d5fd6219506b5393c"},
    {65,"9537c5fdf120482f7d58d25e9ed583f52c02b4e304ea814db1633ad565aed7e9"},
    {65536,"1f8745f0d2d1387ec1af2211a3cf417b2e9e885e853472649c1d979d0e9370e3"}}){
    write(std::string(size,'x'));
    reject(hash,size?"invalid JSON number":"truncated JSON");
  }
  write("null\n");reject("38e0b9de817f645c4bec37c0d4a3e58baecccb040f5718dc069a72c7385a0bed","object required");
  write("{}\n");const std::string empty_hash="ca3d163bab055381827226140568f3bef7eaac187cebd76878e0b63e9e442356";
  reject(empty_hash,"JSON fields mismatch");
  reject(pin,"capture request hash mismatch");
  write("{\"schema\":1,\"schema\":1}\n");
  reject("fdd8ad6a55e43901b06203ff19d7f4cc653a89482f7897303234810f7d943ae4","duplicate JSON key");
  write("-0\n");reject("dde762c792f326de5677fd0629e0a0d9541a153228dd46781c4aeb5e842f460e","JSON number bound/canonical zero");
  write("{}\n");check(chmod(path.c_str(),0644)==0);reject(empty_hash,"unsafe artifact permissions");
  check(chmod(path.c_str(),0600)==0);
  std::filesystem::create_hard_link(path,root/"other");reject(empty_hash,"invalid artifact type/owner");
  std::filesystem::remove(root/"other");
  std::filesystem::rename(path,root/"real");
  std::filesystem::create_symlink(root/"real",path);reject(empty_hash,"cannot open artifact");
  std::filesystem::remove(path);std::filesystem::rename(root/"real",path);
  write(std::string(65537,'x'));reject(pin,"artifact size bound");
  struct sigaction saved{},ignore{};ignore.sa_handler=SIG_IGN;sigemptyset(&ignore.sa_mask);
  check(sigaction(SIGCHLD,&ignore,&saved)==0);
  reject(pin,"exclusive default child reaping required");
  check(sigaction(SIGCHLD,&saved,nullptr)==0);
  std::filesystem::remove_all(root);
#endif
  return 0;
}
