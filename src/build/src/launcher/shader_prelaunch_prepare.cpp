#include "shader_prelaunch_prepare.h"
#include "owned_process.h"
#include "shader_selection.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <exception>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace thps::launcher {
namespace {
struct Failure {const char* message;};
void Require(bool value,const char* message){if(!value)throw Failure{message};}
bool Hex(std::string_view s){return s.size()==64&&std::all_of(s.begin(),s.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');});}
constexpr std::uint64_t kRecipe=65536,kArtifact=512ull*1024*1024,kBundle=2ull*1024*1024*1024;
constexpr std::string_view kTrust="immutable_pinned_worker_interpreter_stdlib_toolchain_dependencies_and_no_session_escape";
// Streaming adaptation of this project's authored profile_migration.cpp SHA256.
// No platform crypto dependency and no pack-sized allocation.
class Sha256 {
 public:
  void Update(std::string_view input) {
    bytes_ += input.size();
    for (unsigned char byte : input) {
      block_[used_++] = byte;
      if (used_ == 64) { Transform(); used_ = 0; }
    }
  }
  std::string Finish() {
    const std::uint64_t bits = bytes_ * 8;
    block_[used_++] = 0x80;
    if (used_ > 56) {
      std::fill(block_.begin() + used_, block_.end(), 0);
      Transform(); used_ = 0;
    }
    std::fill(block_.begin() + used_, block_.begin() + 56, 0);
    for (unsigned i = 0; i < 8; ++i)
      block_[56 + i] = static_cast<std::uint8_t>(bits >> (56 - i * 8));
    Transform();
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (std::uint32_t word : hash_)
      for (int shift = 28; shift >= 0; shift -= 4)
        result.push_back(digits[(word >> shift) & 15]);
    return result;
  }
 private:
  static std::uint32_t R(std::uint32_t v, unsigned n) {
    return (v >> n) | (v << (32 - n));
  }
  void Transform() {
    constexpr std::array<std::uint32_t, 64> k{
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
      0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
      0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
      0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::array<std::uint32_t, 64> w{};
    for (unsigned i = 0; i < 16; ++i)
      for (unsigned j = 0; j < 4; ++j) w[i] = (w[i] << 8) | block_[i * 4 + j];
    for (unsigned i = 16; i < 64; ++i) {
      const auto a = w[i-15], b = w[i-2];
      w[i] = w[i-16] + (R(a,7)^R(a,18)^(a>>3)) + w[i-7] + (R(b,17)^R(b,19)^(b>>10));
    }
    auto [a,b,c,d,e,f,g,h] = hash_;
    for (unsigned i = 0; i < 64; ++i) {
      const auto t1 = h + (R(e,6)^R(e,11)^R(e,25)) + ((e&f)^(~e&g)) + k[i] + w[i];
      const auto t2 = (R(a,2)^R(a,13)^R(a,22)) + ((a&b)^(a&c)^(b&c));
      h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    hash_[0]+=a; hash_[1]+=b; hash_[2]+=c; hash_[3]+=d;
    hash_[4]+=e; hash_[5]+=f; hash_[6]+=g; hash_[7]+=h;
  }
  std::array<std::uint32_t, 8> hash_{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  std::array<std::uint8_t, 64> block_{};
  std::size_t used_ = 0;
  std::uint64_t bytes_ = 0;
};
std::string Digest(std::string_view raw) {
  Sha256 hash; hash.Update(raw); return hash.Finish();
}


// Small bounded JSON value preserving native profile key order. Canonical
// request/output sorting is separate. Duplicate keys and invalid Unicode fail.
struct Json {
  enum Kind { Null, Bool, Number, String, Array, Object } kind=Null;
  std::string text;
  bool boolean=false;
  std::vector<Json> array;
  std::vector<std::pair<std::string,Json>> object;
  Json()=default;
  explicit Json(std::string s):kind(String),text(std::move(s)){}
  explicit Json(bool b):kind(Bool),boolean(b){}
  static Json Num(std::string s){Json j;j.kind=Number;j.text=std::move(s);return j;}
  static Json Obj(){Json j;j.kind=Object;return j;}
  static Json Arr(){Json j;j.kind=Array;return j;}
  Json& Add(std::string key,Json value){object.emplace_back(std::move(key),std::move(value));return *this;}
  const Json& At(std::string_view key) const {
    Require(kind==Object,"JSON object required");
    for(const auto& [k,v]:object)if(k==key)return v;
    throw Failure{"missing JSON field"};
  }
  std::string Str() const{Require(kind==String,"JSON string required");return text;}
  bool Flag() const{Require(kind==Bool,"JSON boolean required");return boolean;}
  std::int64_t Int() const{
    Require(kind==Number && text.find_first_of(".eE")==std::string::npos,"JSON integer required");
    std::int64_t v=0;auto r=std::from_chars(text.data(),text.data()+text.size(),v);
    Require(r.ec==std::errc{}&&r.ptr==text.data()+text.size(),"JSON integer range");return v;
  }
};
void Utf8(std::string& out,unsigned cp){
  Require(cp<=0x10ffff && !(cp>=0xd800&&cp<=0xdfff),"invalid Unicode scalar");
  if(cp<128)out.push_back(char(cp));
  else if(cp<2048){out.push_back(char(0xc0|(cp>>6)));out.push_back(char(0x80|(cp&63)));}
  else if(cp<65536){out.push_back(char(0xe0|(cp>>12)));out.push_back(char(0x80|((cp>>6)&63)));out.push_back(char(0x80|(cp&63)));}
  else {out.push_back(char(0xf0|(cp>>18)));out.push_back(char(0x80|((cp>>12)&63)));out.push_back(char(0x80|((cp>>6)&63)));out.push_back(char(0x80|(cp&63)));}
}
unsigned Codepoint(std::string_view s,std::size_t& at){
  Require(at<s.size(),"truncated UTF8");unsigned c=static_cast<unsigned char>(s[at++]);
  if(c<128)return c;
  unsigned n=0,min=0;
  if(c>=0xc2&&c<=0xdf){n=1;c&=31;min=128;}
  else if(c>=0xe0&&c<=0xef){n=2;c&=15;min=2048;}
  else if(c>=0xf0&&c<=0xf4){n=3;c&=7;min=65536;}
  else throw Failure{"invalid UTF8"};
  while(n--){Require(at<s.size(),"truncated UTF8");unsigned d=static_cast<unsigned char>(s[at++]);Require((d&192)==128,"invalid UTF8");c=(c<<6)|(d&63);}
  Require(c>=min&&c<=0x10ffff&&!(c>=0xd800&&c<=0xdfff),"invalid UTF8 scalar");return c;
}
std::string Quote(std::string_view s){
  constexpr char h[]="0123456789abcdef";std::string out="\"";
  auto u=[&](unsigned c){out+="\\u";for(int shift=12;shift>=0;shift-=4)out.push_back(h[(c>>shift)&15]);};
  for(std::size_t at=0;at<s.size();){
    unsigned c=Codepoint(s,at);
    if(c=='"'||c=='\\'){out.push_back('\\');out.push_back(char(c));}
    else if(c==8)out+="\\b";else if(c==9)out+="\\t";else if(c==10)out+="\\n";else if(c==12)out+="\\f";else if(c==13)out+="\\r";
    else if(c<32||c>=127){if(c<=65535)u(c);else {c-=65536;u(0xd800+(c>>10));u(0xdc00+(c&1023));}}
    else out.push_back(char(c));
  }
  out.push_back('"');return out;
}
std::string Dump(const Json& j,bool sort=true){
  if(j.kind==Json::Null)return "null";
  if(j.kind==Json::Bool)return j.boolean?"true":"false";
  if(j.kind==Json::Number)return j.text;
  if(j.kind==Json::String)return Quote(j.text);
  std::string out=j.kind==Json::Array?"[":"{";bool first=true;
  if(j.kind==Json::Array){for(const auto& v:j.array){if(!first)out+=',';first=false;out+=Dump(v,sort);}}
  else {std::vector<std::size_t> indices;for(std::size_t i=0;i<j.object.size();++i)indices.push_back(i);
    if(sort)std::sort(indices.begin(),indices.end(),[&](auto a,auto b){return j.object[a].first<j.object[b].first;});
    for(auto i:indices){if(!first)out+=',';first=false;out+=Quote(j.object[i].first)+":"+Dump(j.object[i].second,sort);}
  }
  return out+(j.kind==Json::Array?"]":"}");
}
class JsonParser {
 public:
  explicit JsonParser(std::string_view raw):raw_(raw){}
  Json Parse(){Json j=Value(0);Space();Require(at_==raw_.size(),"trailing JSON");return j;}
 private:
  std::string_view raw_;std::size_t at_=0,nodes_=0;
  void Space(){while(at_<raw_.size()&&(raw_[at_]==' '||raw_[at_]=='\r'||raw_[at_]=='\n'||raw_[at_]=='\t'))++at_;}
  bool Take(char c){Space();if(at_<raw_.size()&&raw_[at_]==c){++at_;return true;}return false;}
  unsigned U(){Require(at_+4<=raw_.size(),"truncated Unicode escape");unsigned v=0;for(unsigned i=0;i<4;++i){char c=raw_[at_++];unsigned d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:99;Require(d<16,"invalid Unicode escape");v=v*16+d;}return v;}
  std::string String(){
    Require(Take('"'),"JSON string required");std::string out;
    while(at_<raw_.size()){
      char c=raw_[at_++];if(c=='"')return out;
      Require(static_cast<unsigned char>(c)>=32,"JSON string control");
      if(c!='\\'){--at_;Utf8(out,Codepoint(raw_,at_));}
      else {Require(at_<raw_.size(),"truncated JSON escape");c=raw_[at_++];
        switch(c){case '"':case '\\':case '/':out+=c;break;
          case 'b':out+='\b';break;case 'f':out+='\f';break;case 'n':out+='\n';break;case 'r':out+='\r';break;case 't':out+='\t';break;
          case 'u':{unsigned cp=U();if(cp>=0xd800&&cp<=0xdbff){Require(at_+2<=raw_.size()&&raw_.substr(at_,2)=="\\u","missing surrogate");at_+=2;unsigned lo=U();Require(lo>=0xdc00&&lo<=0xdfff,"invalid surrogate");cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);}Utf8(out,cp);break;}
          default:throw Failure{"invalid JSON escape"};
        }
      }
      Require(out.size()<=32768,"JSON string bound");
    }throw Failure{"unterminated JSON string"};
  }
  Json Value(unsigned depth){
    Require(depth<=32&&++nodes_<=16384,"JSON structural bound");Space();Require(at_<raw_.size(),"truncated JSON");
    if(raw_[at_]=='"')return Json(String());
    if(Take('{')){Json j=Json::Obj();if(Take('}'))return j;do{auto key=String();for(const auto& p:j.object)Require(p.first!=key,"duplicate JSON key");Require(Take(':'),"missing JSON colon");j.Add(std::move(key),Value(depth+1));}while(Take(','));Require(Take('}'),"missing JSON object close");return j;}
    if(Take('[')){Json j=Json::Arr();if(Take(']'))return j;do{j.array.push_back(Value(depth+1));}while(Take(','));Require(Take(']'),"missing JSON array close");return j;}
    for(auto literal:{"true","false","null"}){std::string_view v=literal;if(raw_.substr(at_).starts_with(v)){at_+=v.size();return v=="null"?Json():Json(v=="true");}}
    auto start=at_;if(raw_[at_]=='-')++at_;
    Require(at_<raw_.size()&&raw_[at_]>='0'&&raw_[at_]<='9',"invalid JSON number");
    if(raw_[at_]=='0')++at_;else while(at_<raw_.size()&&raw_[at_]>='0'&&raw_[at_]<='9')++at_;
    // Inputs contain integers only. Floating timeout is emitted, not parsed.
    Require(at_-start<=20&&raw_.substr(start,at_-start)!="-0","JSON number bound/canonical zero");return Json::Num(std::string(raw_.substr(start,at_-start)));
  }
};
std::vector<std::string> Words(std::string_view s){
  std::vector<std::string> out;while(!s.empty()){auto n=s.find(' ');out.emplace_back(s.substr(0,n));if(n==s.npos)break;s.remove_prefix(n+1);}return out;
}
void Keys(const Json& j,std::string_view keys){
  Require(j.kind==Json::Object,"object required");auto names=Words(keys);
  Require(j.object.size()==names.size(),"JSON fields mismatch");for(const auto& k:names)j.At(k);
}

void Path(const std::filesystem::path& p){
  auto s=p.string();
  Require(p.is_absolute()&&s.size()<=4096&&s.find('\0')==s.npos&&p.filename()!=""&&p!=p.root_path()&&
    p.lexically_normal().string()==s&&s.find("//")==s.npos,"canonical absolute path required");
  for(const auto& part:p)Require(part!=".."&&part!=".","path traversal rejected");
}
bool Within(const std::filesystem::path& parent,const std::filesystem::path& path){
  auto a=parent.begin(),b=path.begin();
  for(;a!=parent.end()&&b!=path.end();++a,++b)if(*a!=*b)return false;
  return a==parent.end();
}
struct Recipe {
  Json json;
  std::string raw,desired,previous,sdk,media;
  std::filesystem::path store,capture;
  std::vector<std::pair<std::string,std::string>> pins;
  std::map<std::string,std::string> env;
  unsigned timeout=0;
};
Recipe ParseRecipe(std::string raw){
  Require(raw.size()<=kRecipe,"recipe size bound");Recipe r;r.raw=std::move(raw);r.json=JsonParser(r.raw).Parse();
  Require(Dump(r.json)+"\n"==r.raw,"noncanonical preparation recipe");
  Keys(r.json,"schema capture sdk_identity manifest media_sha256 translator validator desired_request_sha256 worker interpreter runtime_dependencies environment store previous_activation_sha256 timeout_seconds tool_timeout_seconds trust");
  Require(r.json.At("schema").Str()=="thp8.shader-prelaunch-preparation-recipe/v1"&&r.json.At("trust").Str()==kTrust,"unsupported preparation recipe");
  r.store=r.json.At("store").Str();Path(r.store);
  r.desired=r.json.At("desired_request_sha256").Str();Require(Hex(r.desired),"invalid desired request");
  const auto& previous=r.json.At("previous_activation_sha256");
  if(previous.kind!=Json::Null){r.previous=previous.Str();Require(Hex(r.previous),"invalid previous activation");}
  r.sdk=r.json.At("sdk_identity").Str();Require(r.sdk.starts_with("receipt-")&&Hex(std::string_view(r.sdk).substr(8)),"external SDK receipt required");
  r.media=r.json.At("media_sha256").Str();Require(Hex(r.media),"invalid media identity");
  const auto& capture=r.json.At("capture");Keys(capture,"directory request_sha256 result_sha256 profile_sha256");
  r.capture=capture.At("directory").Str();Path(r.capture);
  for(auto key:{"request_sha256","result_sha256","profile_sha256"})Require(Hex(capture.At(key).Str()),"invalid approved capture pin");
  auto pin=[&](const Json& p){Keys(p,"path sha256");auto path=p.At("path").Str(),hash=p.At("sha256").Str();Path(path);Require(Hex(hash),"invalid tool pin");
    for(const auto& existing:r.pins)Require(existing.first!=path,"duplicate artifact path");
    r.pins.emplace_back(path,hash);};
  // First four roles have fixed positional semantics; remaining dependencies
  // are independently pinned, not inferred dynamic-loader closure.
  for(auto role:{"interpreter","worker","translator","validator"})pin(r.json.At(role));
  const auto& deps=r.json.At("runtime_dependencies");
  Require(deps.kind==Json::Array&&deps.array.size()<=64,"dependency count bound");for(const auto& p:deps.array)pin(p);
  const auto& manifest=r.json.At("manifest");Keys(manifest,"path sha256");Path(manifest.At("path").Str());
  Require(Hex(manifest.At("sha256").Str()),"invalid manifest pin");
  const auto seconds=r.json.At("timeout_seconds").Int(),tool_seconds=r.json.At("tool_timeout_seconds").Int();
  Require(seconds>=1&&seconds<=3600&&tool_seconds>=1&&tool_seconds<=120,"worker/tool deadline bound");r.timeout=seconds;
  const auto& env=r.json.At("environment");Require(env.kind==Json::Object&&env.object.size()<=64,"environment bound");
  const auto allowed=Words("PATH LANG LC_ALL HOME XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME LD_LIBRARY_PATH");
  std::size_t bytes=0;
  for(const auto& [k,v]:env.object){auto s=v.Str();Require(std::find(allowed.begin(),allowed.end(),k)!=allowed.end()&&s.size()<=8192&&s.find('\0')==s.npos,"unsupported worker environment");bytes+=k.size()+s.size();r.env.emplace(k,s);}
  Require(bytes<=32768,"environment byte bound");
  return r;
}
#if defined(__linux__)
struct Fd {
  int value=-1;
  explicit Fd(int v=-1):value(v){}
  ~Fd(){if(value>=0)::close(value);}
  Fd(const Fd&)=delete;Fd& operator=(const Fd&)=delete;
  Fd(Fd&& f) noexcept:value(std::exchange(f.value,-1)){}
  Fd& operator=(Fd&& f) noexcept {if(value>=0)::close(value);value=std::exchange(f.value,-1);return *this;}
};
bool Same(const struct stat& a,const struct stat& b){
  return a.st_dev==b.st_dev&&a.st_ino==b.st_ino&&a.st_mode==b.st_mode&&a.st_uid==b.st_uid&&
    a.st_nlink==b.st_nlink&&a.st_size==b.st_size&&a.st_mtim.tv_sec==b.st_mtim.tv_sec&&
    a.st_mtim.tv_nsec==b.st_mtim.tv_nsec&&a.st_ctim.tv_sec==b.st_ctim.tv_sec&&a.st_ctim.tv_nsec==b.st_ctim.tv_nsec;
}
Fd Directory(const std::filesystem::path& path){
  Require(path.is_absolute(),"absolute directory required");
  Fd fd(::open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
  Require(fd.value>=0,"cannot open directory");
  unsigned count=0;
  for(const auto& part:path.relative_path()){
    Require(++count<=128&&part!="..","directory depth/traversal");
    if(part=="."||part.empty())continue;
    Fd next(::openat(fd.value,part.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    Require(next.value>=0,"cannot open directory");fd=std::move(next);
  }
  return fd;
}
void ParentMode(int fd,bool private_parent,bool bundle=false){
  struct stat s{};Require(fstat(fd,&s)==0,"directory stat failed");
  Require((s.st_uid==geteuid()||(bundle&&s.st_uid==0)) &&
    (private_parent?(s.st_mode&07777)==0700:!(s.st_mode&0022)),"unsafe parent ownership/permissions");
}
std::string ReadFile(const std::filesystem::path& path,std::uint64_t limit,bool bundle=false,bool executable=false,bool hash_only=false,std::uint64_t* size=nullptr){
  Path(path);auto parent=Directory(path.parent_path());ParentMode(parent.value,!bundle,bundle);
  Fd fd(::openat(parent.value,path.filename().c_str(),O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC));
  Require(fd.value>=0,"cannot open artifact");struct stat before{},after{},named{};
  Require(fstat(fd.value,&before)==0&&S_ISREG(before.st_mode)&&before.st_nlink==1&&
    (before.st_uid==geteuid()||(bundle&&before.st_uid==0)),"invalid artifact type/owner");
  Require(bundle?!(before.st_mode&0022):((before.st_mode&07777)==0600||(before.st_mode&07777)==0400),"unsafe artifact permissions");
  Require(!executable||(before.st_mode&0111),"artifact is not executable");
  Require(before.st_size>=0&&static_cast<std::uint64_t>(before.st_size)<=limit&&(!bundle||before.st_size>0),"artifact size bound");
  std::string raw;Sha256 hash;std::array<char,65536> buffer{};std::uint64_t count=0;unsigned intr=0;
  for(;;){
    auto n=::read(fd.value,buffer.data(),std::min<std::uint64_t>(buffer.size(),before.st_size+1-count));
    if(n<0&&errno==EINTR){Require(++intr<=64,"read interrupt bound");continue;}
    Require(n>=0,"artifact read failed");if(!n)break;count+=n;
    Require(count<=static_cast<std::uint64_t>(before.st_size),"artifact grew");
    std::string_view block(buffer.data(),n);hash.Update(block);if(!hash_only)raw+=block;
  }
  Require(count==static_cast<std::uint64_t>(before.st_size)&&fstat(fd.value,&after)==0&&
    fstatat(parent.value,path.filename().c_str(),&named,AT_SYMLINK_NOFOLLOW)==0&&
    Same(before,after)&&Same(before,named),"artifact changed during snapshot");
  if(size)*size=count;
  return hash_only?hash.Finish():raw;
}
void Write(const std::filesystem::path& path,std::string_view raw){
  auto parent=Directory(path.parent_path());ParentMode(parent.value,true);
  Fd fd(::openat(parent.value,path.filename().c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
  Require(fd.value>=0,"exclusive evidence creation failed");
  unsigned intr=0;
  while(!raw.empty()){
    auto n=::write(fd.value,raw.data(),raw.size());
    if(n<0&&errno==EINTR){Require(++intr<=64,"write interrupt bound");continue;}
    Require(n>0,"evidence write failed");raw.remove_prefix(n);
  }
  Require(::fsync(fd.value)==0,"evidence fsync failed");
  const int number=std::exchange(fd.value,-1);Require(::close(number)==0,"evidence close failed");
}

void PinInputs(const Recipe& r){
  std::uint64_t total=0;
  for(std::size_t i=0;i<r.pins.size();++i){
    Require(total<kBundle,"aggregate tool bound");std::uint64_t n=0;
    const bool executable=i==0||i==2||i==3;
    Require(ReadFile(r.pins[i].first,std::min(kArtifact,kBundle-total),true,executable,true,&n)==r.pins[i].second,"pinned worker/tool/dependency mismatch");
    total+=n;
  }
  const auto& manifest=r.json.At("manifest");
  Require(ReadFile(manifest.At("path").Str(),4*1024*1024,true,false,true)==manifest.At("sha256").Str(),"manifest pin mismatch");
  const auto& capture=r.json.At("capture");
  for(auto [file,key]:{std::pair{"request.json","request_sha256"},{"result.json","result_sha256"},{"profile.json","profile_sha256"}})
    Require(ReadFile(r.capture/file,65536,false,false,true)==capture.At(key).Str(),"approved capture pin mismatch");
}
void CreateWork(const std::filesystem::path& path){
  auto parent=Directory(path.parent_path());ParentMode(parent.value,false);
  Require(::mkdirat(parent.value,path.filename().c_str(),0700)==0,"new private work directory required");
  auto directory=Directory(path);ParentMode(directory.value,true);
}
Fd Store(const Recipe& r){
  auto parent=Directory(r.store.parent_path());ParentMode(parent.value,false);
  if(r.previous.empty()){
    if(::mkdirat(parent.value,r.store.filename().c_str(),0700)==0)
      Require(fsync(parent.value)==0,"new store parent fsync failed");
    else Require(errno==EEXIST,"cannot create private store");
  }
  auto fd=Directory(r.store);ParentMode(fd.value,true);return fd;
}
void VerifyRegular(const struct stat& s,std::uint64_t maximum){
  Require(S_ISREG(s.st_mode)&&s.st_uid==geteuid()&&s.st_nlink==1&&
    ((s.st_mode&07777)==0600||(s.st_mode&07777)==0400)&&s.st_size>0&&
    static_cast<std::uint64_t>(s.st_size)<=maximum,"invalid candidate artifact");
}
void WriteAll(int fd,std::string_view raw){
  unsigned intr=0;
  while(!raw.empty()){
    const auto n=::write(fd,raw.data(),raw.size());
    if(n<0&&errno==EINTR){Require(++intr<=64,"publication write interrupt bound");continue;}
    Require(n>0,"publication write failed");raw.remove_prefix(n);
  }
}
// Candidate bytes remain pinned during copy. A failed new file is retained for
// inspection; no existing immutable file is ever truncated or overwritten.
void CopyBlob(const std::filesystem::path& source,int store_fd,
              const std::string& name,std::string_view expected,std::uint64_t maximum){
  auto parent=Directory(source.parent_path());ParentMode(parent.value,true);
  Fd input(::openat(parent.value,source.filename().c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));
  struct stat before{},after{},named{};
  Require(input.value>=0&&fstat(input.value,&before)==0,"cannot open candidate artifact");VerifyRegular(before,maximum);
  Fd output(::openat(store_fd,name.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600));
  if(output.value<0){
    Require(errno==EEXIST,"cannot create immutable store artifact");
    Fd existing(::openat(store_fd,name.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));
    struct stat existing_before{},existing_after{},existing_named{};
    Require(existing.value>=0&&fstat(existing.value,&existing_before)==0,"cannot open existing immutable artifact");
    VerifyRegular(existing_before,maximum);
    Require(existing_before.st_size==before.st_size,"existing immutable artifact size conflicts");
    Sha256 hash;std::array<char,65536> buffer{};std::uint64_t count=0;unsigned intr=0;
    for(;;){
      const auto n=::read(existing.value,buffer.data(),std::min<std::uint64_t>(buffer.size(),existing_before.st_size+1-count));
      if(n<0&&errno==EINTR){Require(++intr<=64,"immutable reuse read interrupt bound");continue;}
      Require(n>=0,"immutable reuse read failed");if(!n)break;count+=n;
      Require(count<=static_cast<std::uint64_t>(existing_before.st_size),"immutable reuse artifact grew");
      hash.Update(std::string_view(buffer.data(),n));
    }
    Require(count==static_cast<std::uint64_t>(existing_before.st_size)&&hash.Finish()==expected,"existing immutable artifact conflicts");
    // Matching page-cache bytes may come from a previous failed fsync. Establish
    // data durability on this held inode before reusing it in a new selector.
    Require(fsync(existing.value)==0,"immutable reuse fsync failed");
    Require(fstat(existing.value,&existing_after)==0&&fstatat(store_fd,name.c_str(),&existing_named,AT_SYMLINK_NOFOLLOW)==0&&
      Same(existing_before,existing_after)&&Same(existing_before,existing_named),"immutable reuse artifact changed");
    // Recheck the source too even when destination already exists.
    Require(ReadFile(source,maximum,false,false,true)==expected,"candidate artifact mismatch");
    return;
  }
  Sha256 hash;std::array<char,65536> buffer{};std::uint64_t count=0;unsigned intr=0;
  for(;;){
    const auto n=::read(input.value,buffer.data(),std::min<std::uint64_t>(buffer.size(),before.st_size+1-count));
    if(n<0&&errno==EINTR){Require(++intr<=64,"publication read interrupt bound");continue;}
    Require(n>=0,"candidate read failed");if(!n)break;count+=n;
    Require(count<=static_cast<std::uint64_t>(before.st_size),"candidate grew during copy");
    const std::string_view block(buffer.data(),n);hash.Update(block);WriteAll(output.value,block);
  }
  Require(count==static_cast<std::uint64_t>(before.st_size)&&hash.Finish()==expected&&
    fstat(input.value,&after)==0&&fstatat(parent.value,source.filename().c_str(),&named,AT_SYMLINK_NOFOLLOW)==0&&
    Same(before,after)&&Same(before,named),"candidate changed during copy");
  Require(fsync(output.value)==0,"immutable artifact fsync failed");
  int number=std::exchange(output.value,-1);Require(::close(number)==0,"immutable artifact close failed");
}
std::string ActiveHash(const std::filesystem::path& store,int fd){
  struct stat s{};
  if(fstatat(fd,"active.json",&s,AT_SYMLINK_NOFOLLOW)<0){
    Require(errno==ENOENT,"cannot inspect active selector");return {};
  }
  return ReadFile(store/"active.json",16384,false,false,true);
}
std::string TemporaryName(){
  std::array<unsigned char,16> bytes{};std::size_t at=0;unsigned intr=0;
  while(at<bytes.size()){
    auto n=getrandom(bytes.data()+at,bytes.size()-at,GRND_NONBLOCK);
    if(n<0&&errno==EINTR){Require(++intr<=64,"selection nonce interrupt bound");continue;}
    Require(n>0,"cannot obtain selection nonce");at+=n;
  }
  constexpr char hex[]="0123456789abcdef";std::string name=".selection-native-";
  for(auto b:bytes){name.push_back(hex[b>>4]);name.push_back(hex[b&15]);}
  return name+".json";
}

void PrepareLinux(const std::filesystem::path& recipe_path,std::string_view recipe_sha,
                  const std::filesystem::path& work,const std::filesystem::path& expected_store,
                  std::string_view expected_request,ShaderPrelaunchPrepareResult& result,bool& commit_attempted){
  auto raw=ReadFile(recipe_path,kRecipe);
  Require(Digest(raw)==recipe_sha,"preparation recipe hash mismatch");
  const auto r=ParseRecipe(std::move(raw));
  // External launcher authority joins BEFORE opening live store, creating work,
  // or invoking any tool. A recipe cannot authorize a different target.
  Require(r.store.string()==expected_store.string()&&r.desired==expected_request,"recipe differs from caller store/request authority");
  Require(!Within(work,r.store)&&!Within(r.store,work)&&!Within(work,r.capture)&&!Within(r.capture,work),"work overlaps live store or capture evidence");
  Require(!Within(r.store,r.capture)&&!Within(r.capture,r.store),"capture tree overlaps live store");
  const std::filesystem::path manifest=r.json.At("manifest").At("path").Str();
  Require(!Within(r.store,manifest)&&!Within(work,manifest)&&!Within(work,recipe_path),"manifest or recipe overlaps output");
  for(const auto& pin:r.pins)
    Require(!Within(r.store,pin.first)&&!Within(work,pin.first),"tool or dependency overlaps output");
  PinInputs(r);
  result.store=r.store;result.request_sha256=r.desired;
  CreateWork(work);
  Write(work/"recipe.json",r.raw);
  const auto candidate=work/"candidate",receipt=work/"candidate-result.json",log=work/"worker.log";
  const std::vector<std::string> argv={r.pins[0].first,"-I","-S",r.pins[1].first,
    "--recipe",(work/"recipe.json").string(),"--recipe-sha256",std::string(recipe_sha),
    "--candidate",candidate.string(),"--result",receipt.string()};
  Json args=Json::Arr();for(const auto& a:argv)args.array.emplace_back(a);
  Json argv_json=Json::Obj();argv_json.Add("argv",std::move(args));Write(work/"argv.json",Dump(argv_json)+"\n");
  const std::array limits{internal::OwnedProcessFileLimit{log,8*1024*1024},
    internal::OwnedProcessFileLimit{receipt,65536}};
  const auto process=internal::RunOwnedProcess(argv,r.env,work,log,r.timeout,limits);
  Require(process.has_code&&process.returncode==0&&!process.cleanup&&!process.leftovers&&
    std::string_view(process.status)=="exited","candidate worker did not exit cleanly");
  // The worker may finish between polling opportunities; apply the accepted
  // output bound once more to the completed log, even though it is not authority.
  ReadFile(log,8*1024*1024,false,false,true);
  // No live store access above this line. Worker semantic validation is trusted
  // only through the pinned immutable zipapp/interpreter/toolchain contract.
  PinInputs(r);
  Require(ReadFile(work/"recipe.json",kRecipe)==r.raw,"worker recipe snapshot changed");
  const auto receipt_raw=ReadFile(receipt,65536);
  const auto document=JsonParser(receipt_raw).Parse();
  Require(Dump(document)+"\n"==receipt_raw,"noncanonical candidate result");
  Keys(document,"schema recipe_sha256 status request_sha256 activation_sha256 pack_sha256 variant_count");
  Require(document.At("schema").Str()=="thp8.shader-prelaunch-candidate/v1"&&
    document.At("status").Str()=="prepared"&&document.At("recipe_sha256").Str()==recipe_sha&&
    document.At("request_sha256").Str()==r.desired,"candidate result authority mismatch");
  Require(Hex(document.At("activation_sha256").Str())&&Hex(document.At("pack_sha256").Str())&&
    document.At("variant_count").Int()>=1&&document.At("variant_count").Int()<=4096,"candidate result identity/count");
  const auto prepared=ReadShaderSelection(candidate,r.desired);
  Require(prepared.ok,"native candidate byte/catalog validation failed");
  Require(prepared.activation_sha256==document.At("activation_sha256").Str()&&
    prepared.pack_sha256==document.At("pack_sha256").Str()&&prepared.sdk_identity==r.sdk,"candidate result differs from selection");
  const auto activation_raw=ReadFile(candidate/"active.json",16384);
  Require(Digest(activation_raw)==prepared.activation_sha256,"candidate selector changed");
  const auto activation=JsonParser(activation_raw).Parse();
  const auto& request=activation.At("request");
  Require(request.At("variant_count").Int()==document.At("variant_count").Int()&&
    request.At("profile_sha256").Str()==r.json.At("capture").At("profile_sha256").Str()&&
    request.At("media_sha256").Str()==r.media&&request.At("sdk_identity").Str()==r.sdk&&
    request.At("translator_sha256").Str()==r.pins[2].second&&request.At("validator_sha256").Str()==r.pins[3].second,"candidate content pins differ from recipe");
  const auto catalog=request.At("catalog_sha256").Str();Require(Hex(catalog),"candidate catalog identity");
  const auto activation_name="activation-"+prepared.activation_sha256+".json";
  Require(ReadFile(candidate/activation_name,16384)==activation_raw,"candidate activation artifact mismatch");
  Require(ReadFile(receipt,65536)==receipt_raw,"candidate result changed");
  result.activation_sha256=prepared.activation_sha256;result.pack_sha256=prepared.pack_sha256;

  auto store=Store(r);
  Fd lock(::openat(store.value,".selection.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600));
  struct stat lock_stat{};
  Require(lock.value>=0&&fstat(lock.value,&lock_stat)==0&&S_ISREG(lock_stat.st_mode)&&
    lock_stat.st_uid==geteuid()&&lock_stat.st_nlink==1&&(lock_stat.st_mode&07777)==0600,"unsafe selection lock");
  Require(flock(lock.value,LOCK_EX|LOCK_NB)==0,"another supervisor owns selection");
  Require(ActiveHash(r.store,store.value)==r.previous,"active selection changed; CAS rejected");
  const auto pack_name="pack-"+prepared.pack_sha256+".zip",catalog_name="catalog-"+catalog+".json";
  CopyBlob(candidate/pack_name,store.value,pack_name,prepared.pack_sha256,kArtifact);
  CopyBlob(candidate/catalog_name,store.value,catalog_name,catalog,4*1024*1024);
  CopyBlob(candidate/activation_name,store.value,activation_name,prepared.activation_sha256,16384);
  Require(fsync(store.value)==0,"content publication fsync failed");
  // Recheck under the cooperating-supervisor lock after all fallible copies.
  Require(ActiveHash(r.store,store.value)==r.previous,"active selection changed before commit");
  const auto temporary=TemporaryName();
  Write(r.store/temporary,activation_raw);
  commit_attempted=true; // Every later error is uncertain, never rejected.
  Require(renameat(store.value,temporary.c_str(),store.value,"active.json")==0,"selector replacement uncertain");
  Require(fsync(store.value)==0,"selector durability uncertain");
  const auto selected=ReadShaderSelection(r.store,r.desired);
  Require(selected.ok&&selected.activation_sha256==prepared.activation_sha256&&selected.pack_sha256==prepared.pack_sha256,"selected store revalidation uncertain");
  result.game_args=selected.game_args;
  result.status="selected"; // Last potentially fallible state publication.
}
#endif
}  // namespace

ShaderPrelaunchPrepareResult PrepareShaderSelection(
    const std::filesystem::path& recipe_path,std::string_view expected_recipe_sha256,
    const std::filesystem::path& new_work_directory,const std::filesystem::path& expected_store,
    std::string_view expected_request_sha256,bool trust_pinned_worker) noexcept {
  ShaderPrelaunchPrepareResult result;bool commit_attempted=false;
  try {
    Require(trust_pinned_worker,"explicit pinned worker trust required");
    Require(Hex(expected_recipe_sha256)&&Hex(expected_request_sha256),"invalid external recipe/request pin");
    Path(recipe_path);Path(new_work_directory);Path(expected_store);
    Require(!Within(expected_store,recipe_path),"recipe lies within live store");
#if defined(__linux__)
    PrepareLinux(recipe_path,expected_recipe_sha256,new_work_directory,expected_store,expected_request_sha256,result,commit_attempted);
#else
    throw Failure{"native shader preparation requires Linux"};
#endif
  }catch(const Failure& failure){result.status=commit_attempted?"commit_uncertain":"rejected";result.error=failure.message;result.game_args.clear();}
   catch(const internal::OwnedProcessFailure& failure){result.status=commit_attempted?"commit_uncertain":"rejected";result.error=failure.message;result.game_args.clear();}
   catch(...){result.status=commit_attempted?"commit_uncertain":"rejected";result.error="native shader preparation failed";result.game_args.clear();}
  return result;
}
}  // namespace thps::launcher
