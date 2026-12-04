#include "shader_profile_capture.h"
#include "owned_process.h"

#include <algorithm>
#include <array>
#include <atomic>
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
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace thps::launcher {
namespace {
struct Failure { const char* message; };
void Require(bool value, const char* message) { if (!value) throw Failure{message}; }
bool Hex(std::string_view s) {
  return s.size()==64 && std::all_of(s.begin(),s.end(),[](char c){
    return (c>='0'&&c<='9')||(c>='a'&&c<='f');
  });
}
constexpr std::string_view kTrust =
  "immutable_receipt_qualified_bundle_dependencies_driver_config_and_no_session_escape";
constexpr std::string_view kSuccess =
  "shader-profile-only: version=1 profile_exported=true guest_module_loaded=false "
  "guest_module_prepared=false guest_resumed=false external_sdk_receipt_required=true "
  "termination=bounded_process_exit";
constexpr std::uint64_t kLog=8*1024*1024, kRequest=65536,
  kArtifact=512ull*1024*1024, kBundle=2ull*1024*1024*1024;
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
void Shape(const Json& j,std::string_view ints="",std::string_view bools="",std::string_view strings="",std::string_view arrays="",std::string_view objects=""){
  Require(j.kind==Json::Object,"profile object required");std::size_t count=0;
  for(auto [names,kind]:{std::pair{ints,Json::Number},{bools,Json::Bool},{strings,Json::String},{arrays,Json::Array},{objects,Json::Object}}){
    for(const auto& name:Words(names)){++count;const auto& v=j.At(name);Require(v.kind==kind,"profile field type");
      if(kind==Json::Number)Require(v.Int()>=0&&v.Int()<=0xffffffffll,"profile uint32 bound");
      if(kind==Json::String)Require(!v.text.empty()&&v.text.size()<=256&&std::all_of(v.text.begin(),v.text.end(),[](unsigned char c){return c<128;}),"profile string bound");
    }
  }Require(j.object.size()==count,"profile fields mismatch");
}
struct Request {Json json;std::string raw,sdk;std::vector<std::pair<std::string,std::string>> pins;std::map<std::string,std::string> env;bool dynamic=false,merge=false;unsigned x=1,y=1;};
void Path(const std::filesystem::path& p){
  auto s=p.string();Require(p.is_absolute()&&s.size()<=4096&&s.find('\0')==s.npos&&p.filename()!=""&&p!=p.root_path(),"absolute bounded path required");
  for(const auto& part:p)Require(part!="..","path traversal rejected");
  Require(p.lexically_normal().string()==s&&s.find("//")==s.npos,"canonical native path required");
}
Request ParseRequest(std::string raw){
  Require(raw.size()<=kRequest,"request bound");Request r;r.raw=std::move(raw);r.json=JsonParser(r.raw).Parse();
  Require(Dump(r.json)+"\n"==r.raw,"noncanonical capture request");
  Keys(r.json,"schema title supervisor plugin runtime_dependencies sdk_identity gpu_flags environment trust");
  Require(r.json.At("schema").Str()=="thp8.shader-profile-preparation-request/v1"&&r.json.At("trust").Str()==kTrust,"unsupported capture request");
  r.sdk=r.json.At("sdk_identity").Str();Require(r.sdk.starts_with("receipt-")&&Hex(std::string_view(r.sdk).substr(8)),"external SDK receipt required");
  const auto& flags=r.json.At("gpu_flags");Keys(flags,"constants_dynamic_offsets constants_descriptor_write_merge draw_resolution_scale_x draw_resolution_scale_y");
  r.dynamic=flags.At("constants_dynamic_offsets").Flag();r.merge=flags.At("constants_descriptor_write_merge").Flag();
  auto x=flags.At("draw_resolution_scale_x").Int(),y=flags.At("draw_resolution_scale_y").Int();Require(x>=1&&x<=3&&y>=1&&y<=3,"scale bound");r.x=x;r.y=y;
  auto pin=[&](const Json& v){Keys(v,"path sha256");auto p=v.At("path").Str(),h=v.At("sha256").Str();Path(p);Require(Hex(h),"invalid artifact pin");for(const auto& a:r.pins)Require(a.first!=p,"duplicate artifact path");r.pins.emplace_back(p,h);};
  for(auto name:{"title","supervisor","plugin"})pin(r.json.At(name));
  const auto& deps=r.json.At("runtime_dependencies");Require(deps.kind==Json::Array&&deps.array.size()>=1&&deps.array.size()<=64,"dependency count bound");for(const auto& p:deps.array)pin(p);
  const std::filesystem::path title=r.pins[0].first,plugin=r.pins[2].first;
  Require(title.parent_path()==plugin.parent_path()&&(plugin.filename()=="librexgpu-xenos.so"||plugin.filename()=="librexgpu-xenosrd.so"||plugin.filename()=="librexgpu-xenosd.so"),"plugin must be beside title");
  const auto& env=r.json.At("environment");Require(env.kind==Json::Object&&env.object.size()<=64,"environment bound");
  const auto allowed=Words("PATH DISPLAY WAYLAND_DISPLAY XDG_RUNTIME_DIR DBUS_SESSION_BUS_ADDRESS LD_LIBRARY_PATH VK_ICD_FILENAMES VK_DRIVER_FILES SDL_VIDEODRIVER LANG LC_ALL HOME XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME");
  std::size_t bytes=0;for(const auto& [k,v]:env.object){auto s=v.Str();Require(std::find(allowed.begin(),allowed.end(),k)!=allowed.end()&&s.size()<=8192&&s.find('\0')==s.npos,"unsupported environment");bytes+=k.size()+s.size();r.env.emplace(k,s);}Require(bytes<=32768,"environment byte bound");
  return r;
}
std::vector<std::string> Argv(const Request& r,const std::filesystem::path& d){
  return {r.pins[1].first,"--launcher-game="+r.pins[0].first,"--launcher-breadcrumb="+(d/"child-exit.json").string(),"--",
    "--game_data_root="+(d/"empty-game").string(),"--user_data_root="+(d/"user").string(),"--gpu_plugin=xenos",
    "--gpu_shader_pack_strict=true","--gpu_shader_profile_only=true","--async_shader_compilation=false",
    "--vulkan_shader_profile_output="+(d/"profile.json").string(),"--gpu_shader_pack_path=","--gpu_shader_pack_sha256=",
    "--gpu_shader_pack_sdk_identity=","--gpu_shader_pack_missing_capture_dir=","--render_target_path_vulkan=fbo",
    std::string("--gpu_constants_dynamic_offsets=")+(r.dynamic?"true":"false"),
    std::string("--gpu_constants_descriptor_write_merge=")+(r.merge?"true":"false"),
    "--draw_resolution_scale_x="+std::to_string(r.x),"--draw_resolution_scale_y="+std::to_string(r.y),
    "--log_file="+(d/"run.log").string(),"--log_level=info"};
}

void ValidateProfile(std::string_view raw,const Request& r){
  Require(raw.size()<=65536,"profile size bound");
  const auto p=JsonParser(raw).Parse();
  Require(Dump(p,false)+"\n"==raw,"noncanonical native profile");
  Shape(p,"modification_version modification_bits system_constants_size system_constants_alignment",
    "external_sdk_compiler_receipt_required system_constants_layout_requirement_satisfied",
    "schema device_qualification entry_point specialization variant_stage_contract system_constants_vulkan_layout_requirement",
    "system_fields system_flags","features renderer enabled_device descriptors");
  const auto& f=p.At("features");const auto& renderer=p.At("renderer");
  const auto& device=p.At("enabled_device");const auto& d=p.At("descriptors");
  Shape(f,"spirv_version max_storage_buffer_range",
    "full_draw_index_uint32 vertex_pipeline_stores_and_atomics fragment_stores_and_atomics clip_distance cull_distance image_view_format_swizzle signed_zero_inf_nan_preserve_float32 denorm_flush_to_zero_float32 rounding_mode_rte_float32 fragment_shader_sample_interlock demote_to_helper_invocation sample_rate_shading");
  Shape(renderer,"draw_resolution_scale_x draw_resolution_scale_y guest_shader_vertex_stages",
    "native_2x_msaa_with_attachments native_2x_msaa_no_attachments edram_fragment_shader_interlock constants_dynamic_offsets constants_descriptor_write_merge");
  Shape(device,"api_version vendor_id device_id driver_version",
    "khr_spirv_1_4_enabled_or_promoted scalar_block_layout_enabled geometry_shader_enabled tessellation_shader_enabled");
  Shape(d,"shared_memory_and_edram_set constants_set mutable_layouts_start textures_vertex_set textures_pixel_set set_count shared_memory_binding shared_memory_descriptor_type shared_memory_count_log2 shared_memory_descriptor_count shared_memory_range_bytes shared_memory_array_stride edram_binding edram_descriptor_type edram_descriptor_count edram_array_stride shared_memory_stage_flags edram_stage_flags constant_buffer_count float_constant_array_stride bool_constant_offset bool_constant_uvec4_count loop_constant_offset loop_constant_uvec4_count bool_loop_array_stride fetch_constant_uvec4_count fetch_constant_array_stride texture_descriptor_type sampler_descriptor_type texture_sampler_descriptor_count_per_binding texture_vertex_stage_flags texture_pixel_stage_flags",
    "edram_binding_present texture_sampler_ordered_metadata_required_per_source",
    "shared_memory_offset_rule edram_range texture_binding_rule sampler_binding_rule","constant_buffers");
  Require(p.At("schema").Str()=="rex.spirv-translation-profile/v1" &&
    p.At("device_qualification").Str()=="actual_created_device_enabled_properties_not_support_query_not_cross_device_proof" &&
    p.At("modification_version").Int()==12 && p.At("modification_bits").Int()==64 &&
    p.At("entry_point").Str()=="main" && p.At("specialization").Str()=="null" &&
    p.At("system_constants_vulkan_layout_requirement").Str()=="scalar_block_layout" &&
    p.At("system_constants_layout_requirement_satisfied").Flag() &&
    p.At("external_sdk_compiler_receipt_required").Flag() &&
    device.At("scalar_block_layout_enabled").Flag() &&
    !renderer.At("edram_fragment_shader_interlock").Flag(),"unsupported profile contract");
  const auto api=device.At("api_version").Int(),version=f.At("spirv_version").Int();
  const auto minor=(api>>12)&1023;
  Require(!(api>>29)&&((api>>22)&127)==1&&minor>=1,"unsupported Vulkan version");
  Require(version==0x10000||version==0x10300||version==0x10400||version==0x10500,"unsupported SPIRV version");
  Require(version<0x10400||device.At("khr_spirv_1_4_enabled_or_promoted").Flag(),"SPIRV not enabled");
  Require(minor!=1||version<=0x10400,"SPIRV exceeds Vulkan profile");
  Require(renderer.At("constants_dynamic_offsets").Flag()==r.dynamic &&
    renderer.At("constants_descriptor_write_merge").Flag()==r.merge &&
    renderer.At("draw_resolution_scale_x").Int()==r.x &&
    renderer.At("draw_resolution_scale_y").Int()==r.y,"actual renderer differs from request");
  const auto& fields=p.At("system_fields").array;const auto& flags=p.At("system_flags").array;
  Require(!fields.empty()&&fields.size()<=128&&!flags.empty()&&flags.size()<=64,"profile ABI array bound");
  std::set<std::string> names;
  for(auto row:fields){
    const auto member=row.At("guest_spirv_member").Int();
    Require(member>=-1&&member<128,"guest member bound");
    row.object.erase(std::remove_if(row.object.begin(),row.object.end(),[](const auto& a){return a.first=="guest_spirv_member";}),row.object.end());
    Shape(row,"offset size host_array_rank extent_0 extent_1 stride_0 stride_1 spirv_array_stride","","name scalar_type spirv_type");
    Require(names.insert(row.At("name").Str()).second&&row.At("size").Int()>0 &&
      row.At("offset").Int()+row.At("size").Int()<=p.At("system_constants_size").Int(),"system field range");
  }
  names.clear();
  for(const auto& row:flags){
    Shape(row,"shift width mask","","name");
    auto shift=row.At("shift").Int(),width=row.At("width").Int();
    Require(names.insert(row.At("name").Str()).second && width>=1&&width<=32&&shift+width<=32 &&
      row.At("mask").Int()==(((1ll<<width)-1)<<shift),"system flag range");
  }
  const auto& buffers=d.At("constant_buffers").array;
  Require(buffers.size()==5&&d.At("constant_buffer_count").Int()==5,"constant buffer count");
  for(std::size_t i=0;i<buffers.size();++i){
    Shape(buffers[i],"binding count descriptor_type stage_flags","","name");
    Require(buffers[i].At("binding").Int()==static_cast<std::int64_t>(i)&&buffers[i].At("count").Int()==1 &&
      buffers[i].At("descriptor_type").Int()==(r.dynamic?8:6),"constant buffer resolved layout");
  }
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
void Pin(const Request& r){
  std::uint64_t total=0;
  for(std::size_t i=0;i<r.pins.size();++i){
    Require(total<kBundle,"aggregate artifact bound");std::uint64_t n=0;
    Require(ReadFile(r.pins[i].first,std::min(kArtifact,kBundle-total),true,i<2,true,&n)==r.pins[i].second,"bundle hash mismatch");
    total+=n;
  }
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
void CreateOutput(const std::filesystem::path& path){
  Path(path);auto parent=Directory(path.parent_path());ParentMode(parent.value,false);
  Require(::mkdirat(parent.value,path.filename().c_str(),0700)==0,"new output directory required");
  auto output=Directory(path);ParentMode(output.value,true);
  for(auto name:{"empty-game","user"})Require(::mkdirat(output.value,name,0700)==0,"private work directory creation failed");
}
bool EmptyGame(const std::filesystem::path& path){
  auto fd=Directory(path);ParentMode(fd.value,true);
  DIR* stream=fdopendir(fd.value);Require(stream,"directory enumeration failed");fd.value=-1;
  bool empty=true;errno=0;
  while(auto* entry=readdir(stream)){std::string_view n=entry->d_name;if(n!="."&&n!=".."){empty=false;break;}}
  const int error=errno;closedir(stream);Require(error==0,"directory enumeration failed");return empty;
}
using Process = internal::OwnedProcessResult;
Process Run(const std::vector<std::string>& argv,const Request& r,
            const std::filesystem::path& directory,unsigned timeout) {
  const std::array<internal::OwnedProcessFileLimit,4> limits{{
    {directory/"run.log",kLog},{directory/"stdio.log",kLog},
    {directory/"profile.json",65536},{directory/"child-exit.json",512}}};
  try {
    return internal::RunOwnedProcess(argv,r.env,
      std::filesystem::path(r.pins[0].first).parent_path(),
      directory/"stdio.log",timeout,limits);
  } catch(const internal::OwnedProcessFailure& failure) {
    throw Failure{failure.message};
  }
}

Json ProcessJson(const Process& p){
  Json j=Json::Obj();
  j.Add("returncode",p.has_code?Json::Num(std::to_string(p.returncode)):Json())
    .Add("cleanup_requested",Json(p.cleanup)).Add("leftovers",Json(p.leftovers)).Add("status",Json(std::string(p.status)));
  return j;
}
Json Evidence(const std::filesystem::path& directory){
  Json j=Json::Obj();
  for(const auto& [name,limit]:std::vector<std::pair<const char*,std::uint64_t>>{
    {"request.json",kRequest},{"argv.json",kRequest},{"profile.json",65536},{"child-exit.json",512},{"run.log",kLog},{"stdio.log",kLog}})
    j.Add(name,Json(Digest(ReadFile(directory/name,limit))));
  return j;
}
std::string Qualify(const std::filesystem::path& directory,const Request& r,const Process& process){
  Require(process.has_code&&process.returncode==0&&!process.cleanup&&!process.leftovers&&std::string_view(process.status)=="exited","native operation did not exit cleanly");
  Require(ReadFile(directory/"child-exit.json",512)==
    "{\n  \"tool\": \"thps_p8_launch\",\n  \"schema_version\": 2,\n  \"exit_status\": 0,\n  \"signalled\": false\n}\n","authoritative child exit0 required");
  std::string logs=ReadFile(directory/"run.log",kLog)+"\n"+ReadFile(directory/"stdio.log",kLog);
  for(std::size_t at=0;at<logs.size();)Codepoint(logs,at);
  unsigned markers=0;std::string_view rest=logs;
  while(!rest.empty()){
    auto end=rest.find('\n');auto line=rest.substr(0,end);
    Require(line.size()+(end!=rest.npos)<=65536,"log line size bound");
    if(line.find(kSuccess)!=line.npos){
      while(!line.empty()&&(line.back()=='\r'||line.back()=='\n'))line.remove_suffix(1);
      Require(line.ends_with(kSuccess),"profile marker has trailing fields");++markers;
    }
    if(end==rest.npos)break;
    rest.remove_prefix(end+1);
  }
  Require(markers>=1&&markers<=2,"positive profile completion required");
  for(auto bad:{"Strict GPU stop:","Strict SPIR-V pack activated:","Entrypoint XEX not found:","Failed to load XEX","Initializing shader storage for title","Execution complete"})
    Require(logs.find(bad)==logs.npos,"fatal/guest execution marker present");
  Require(EmptyGame(directory/"empty-game"),"empty game root changed");
  auto raw=ReadFile(directory/"profile.json",65536);ValidateProfile(raw,r);return raw;
}
ShaderProfileCaptureResult CaptureLinux(const std::filesystem::path& request_path,std::string_view expected,const std::filesystem::path& output,unsigned timeout){
  struct sigaction action{};
  Require(sigaction(SIGCHLD,nullptr,&action)==0&&action.sa_handler==SIG_DFL&&!(action.sa_flags&SA_NOCLDWAIT),"exclusive default child reaping required");
  auto raw=ReadFile(request_path,kRequest);
  Require(Digest(raw)==expected,"capture request hash mismatch");
  auto request=ParseRequest(std::move(raw));Pin(request);
  CreateOutput(output);
  Write(output/"request.json",request.raw);
  const auto argv=Argv(request,output);Json argv_json=Json::Obj(),values=Json::Arr();
  for(const auto& a:argv)values.array.emplace_back(a);
  argv_json.Add("argv",std::move(values));
  const auto argv_raw=Dump(argv_json)+"\n";Require(argv_raw.size()<=kRequest,"argv size bound");Write(output/"argv.json",argv_raw);
  ShaderProfileCaptureResult result;result.status="failed";result.request_sha256=std::string(expected);
  Json evidence=Json::Obj(),process_json;std::string profile;
  try {
    const auto process=Run(argv,request,output,timeout);process_json=ProcessJson(process);
    const auto before=Evidence(output);
    profile=Qualify(output,request,process);
    Pin(request);
    evidence=Evidence(output);
    Require(Dump(before)==Dump(evidence)&&evidence.At("profile.json").Str()==Digest(profile),"capture evidence changed");
    result.profile_sha256=Digest(profile);result.status="qualified";result.qualified=true;
  }catch(const Failure& failure){
    result.qualified=false;result.profile_sha256.clear();result.status="failed";
    result.error=failure.message;profile.clear();evidence=Json::Obj();
  }catch(...){
    result.qualified=false;result.profile_sha256.clear();result.status="failed";
    result.error="native capture qualification failed";profile.clear();evidence=Json::Obj();
  }
  Json report=Json::Obj();
  report.Add("schema",Json(std::string("thp8.shader-profile-preparation/v1")))
    .Add("status",Json(result.status)).Add("qualified",Json(result.qualified))
    .Add("request_sha256",Json(result.request_sha256)).Add("sdk_identity",Json(request.sdk))
    .Add("profile_sha256",result.qualified?Json(result.profile_sha256):Json())
    .Add("process",std::move(process_json)).Add("timeout_seconds",Json::Num(std::to_string(timeout)+".0"))
    .Add("evidence_sha256",std::move(evidence))
    .Add("termination_scope",Json(std::string("bounded_process_exit_not_joined_teardown")))
    .Add("authority_scope",Json(std::string("externally_pinned_bundle_and_SDK_not_dynamic_loader_attestation_or_disc_measurement")))
    .Add("profile_scope",Json(std::string("this_device_probe_only_not_guest_shader_execution_or_cross_device_proof")))
    .Add("readiness_scope",Json(std::string("positive_marker_after_native_ready_export_complete_not_request_strings")))
    .Add("evidence_scope",Json(std::string("owner_local_no_hostile_same_uid_or_unique_run_cryptographic_attribution")))
    .Add("activation_performed",Json(false));
  const auto report_raw=Dump(report)+"\n";Require(report_raw.size()<=kRequest,"result size bound");
  Write(output/"result.json",report_raw); // LAST; no overwrite/retry/cleanup.
  result.result_sha256=Digest(report_raw);return result;
}
#endif
}  // namespace

ShaderProfileCaptureResult CaptureShaderProfile(
    const std::filesystem::path& request_path,std::string_view expected_request_sha256,
    const std::filesystem::path& output,unsigned timeout_seconds,bool trust_immutable_bundle) noexcept {
  try {
    // Capture owns process-wide cancellation handlers and must not overlap.
    static std::atomic_flag active=ATOMIC_FLAG_INIT;
    Require(!active.test_and_set(),"profile capture already active");
    struct Release {std::atomic_flag& flag;~Release(){flag.clear();}} release{active};
    Require(trust_immutable_bundle,"explicit immutable native bundle trust required");
    Require(Hex(expected_request_sha256),"invalid external capture request hash");
    Require(timeout_seconds>=1&&timeout_seconds<=120,"capture timeout outside bounds");
#if defined(__linux__)
    return CaptureLinux(request_path,expected_request_sha256,output,timeout_seconds);
#else
    (void)request_path;(void)output;throw Failure{"native profile capture requires Linux"};
#endif
  }catch(const Failure& failure){ShaderProfileCaptureResult r;r.status="failed";r.error=failure.message;return r;}
   catch(...){ShaderProfileCaptureResult r;r.status="failed";r.error="native profile capture failed";return r;}
}
}  // namespace thps::launcher
