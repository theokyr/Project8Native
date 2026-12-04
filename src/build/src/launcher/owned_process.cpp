#include "owned_process.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <ctime>
#include <set>
#include <string_view>
#include <utility>

#if defined(__linux__)
#include <cerrno>
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace thps::launcher::internal {
namespace {
void Require(bool value, const char* message) {
  if (!value) throw OwnedProcessFailure{message};
}
bool BoundedPath(const std::filesystem::path& path) {
  const auto value=path.string();
  return path.is_absolute()&&!value.empty()&&value.size()<=4096&&
    value.find('\0')==std::string::npos;
}
void Validate(const std::vector<std::string>& argv,
              const std::map<std::string,std::string>& environment,
              const std::filesystem::path& cwd,
              const std::filesystem::path& stdio_log,unsigned timeout,
              std::span<const OwnedProcessFileLimit> limits) {
  Require(!argv.empty()&&argv.size()<=128,"worker argv count bound");
  Require(BoundedPath(argv.front())&&BoundedPath(cwd)&&BoundedPath(stdio_log),
          "worker absolute bounded paths required");
  Require(timeout>=1&&timeout<=3600,"worker timeout outside bounds");
  std::size_t total=0;
  for(const auto& arg:argv) {
    Require(arg.find('\0')==std::string::npos&&arg.size()<=8192,"worker argument bound");
    total+=arg.size()+1;
    Require(total<=65536,"worker aggregate argv bound");
  }
  Require(environment.size()<=64,"worker environment count bound");
  total=0;
  for(const auto& [key,value]:environment) {
    Require(!key.empty()&&key.find_first_of("=\0",0,2)==std::string::npos&&
      value.find('\0')==std::string::npos&&key.size()<=256&&value.size()<=8192,
      "worker environment field bound");
    total+=key.size()+value.size();
    Require(total<=32768,"worker aggregate environment bound");
  }
  Require(!limits.empty()&&limits.size()<=64,"worker file limit count bound");
  bool stdio_bounded=false;
  std::set<std::filesystem::path> unique;
  for(const auto& limit:limits) {
    Require(BoundedPath(limit.path)&&limit.max_bytes>0&&
      limit.max_bytes<=2ull*1024*1024*1024&&unique.insert(limit.path).second,
      "worker file limit invalid");
    if(limit.path==stdio_log)stdio_bounded=true;
  }
  Require(stdio_bounded,"worker stdio limit required");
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
std::vector<std::string> Words(std::string_view s){
  std::vector<std::string> out;while(!s.empty()){auto n=s.find(' ');out.emplace_back(s.substr(0,n));if(n==s.npos)break;s.remove_prefix(n+1);}return out;
}

bool Oversized(std::span<const OwnedProcessFileLimit> limits) {
  for(const auto& limit:limits) {
    struct stat s{};
    if(lstat(limit.path.c_str(),&s)<0) {
      if(errno==ENOENT)continue;
      return true;
    }
    if(!S_ISREG(s.st_mode)||s.st_size<0||
       static_cast<std::uint64_t>(s.st_size)>limit.max_bytes)return true;
  }
  return false;
}
using Clock=std::chrono::steady_clock;
// Status assignments during owned-child cleanup must never allocate or throw.
using Process = OwnedProcessResult;
volatile sig_atomic_t capture_cancelled=0;
void CaptureSignal(int value) noexcept { capture_cancelled=value; }
// Standalone supervisor operation owns process signal dispositions. Caller must
// not start threads/change dispositions concurrently. No handler does I/O.
class CaptureSignals {
 public:
  CaptureSignals(){
    sigemptyset(&set_);sigaddset(&set_,SIGINT);sigaddset(&set_,SIGTERM);
    try {
      Require(sigprocmask(SIG_BLOCK,&set_,&old_mask_)==0,"cannot block capture signals");masked_=true;
      Require(!sigismember(&old_mask_,SIGINT)&&!sigismember(&old_mask_,SIGTERM),"capture cancellation signals must be unblocked");
      capture_cancelled=0;
      struct sigaction action{};action.sa_handler=CaptureSignal;sigemptyset(&action.sa_mask);
      Require(sigaction(SIGINT,&action,&old_int_)==0,"cannot install capture cancellation");int_=true;
      Require(sigaction(SIGTERM,&action,&old_term_)==0,"cannot install capture cancellation");term_=true;
    }catch(...){Restore();throw;}
  }
  ~CaptureSignals(){Restore();}
  CaptureSignals(const CaptureSignals&)=delete;
  CaptureSignals& operator=(const CaptureSignals&)=delete;
  bool Parent() noexcept {return sigprocmask(SIG_SETMASK,&old_mask_,nullptr)==0;}
  bool Child() const noexcept {
    struct sigaction action{};action.sa_handler=SIG_DFL;sigemptyset(&action.sa_mask);
    return sigaction(SIGINT,&action,nullptr)==0&&sigaction(SIGTERM,&action,nullptr)==0&&
      sigprocmask(SIG_SETMASK,&old_mask_,nullptr)==0;
  }
  bool Cancelled() const noexcept {return capture_cancelled!=0;}
  void Finish(Process& p) noexcept {
    if(sigprocmask(SIG_BLOCK,&set_,nullptr)<0)p.status="signal_restore_failed";
    if(Cancelled())p.status="cancelled";
    if(!Restore())p.status="signal_restore_failed";
  }
 private:
  bool Restore() noexcept{
    bool ok=true;
    if(int_){if(sigaction(SIGINT,&old_int_,nullptr)<0)ok=false;int_=false;}
    if(term_){if(sigaction(SIGTERM,&old_term_,nullptr)<0)ok=false;term_=false;}
    if(masked_){if(sigprocmask(SIG_SETMASK,&old_mask_,nullptr)<0)ok=false;masked_=false;}
    return ok;
  }
  sigset_t set_{},old_mask_{};
  struct sigaction old_int_{},old_term_{};
  bool masked_=false,int_=false,term_=false;
};
void Pause() noexcept {
  struct timespec remaining{0,25000000};
  unsigned intr=0;
  while(nanosleep(&remaining,&remaining)<0&&errno==EINTR&&++intr<=64){}
}
// Returns -1 on UNKNOWN census, never interprets an I/O failure as empty.
int Members(pid_t leader) noexcept{
  DIR* dir=opendir("/proc");if(!dir)return -1;int result=0;unsigned count=0;
  try {
    for(;;){
      errno=0;
      auto* entry=readdir(dir);
      if(!entry){if(errno)result=-1;break;}
      if(++count>131072){result=-1;break;}
      std::string name=entry->d_name;
      if(name.empty()||!std::all_of(name.begin(),name.end(),[](char c){return c>='0'&&c<='9';}))continue;
      Fd fd(::open(("/proc/"+name+"/stat").c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
      if(fd.value<0){if(errno==ENOENT||errno==ESRCH)continue;result=-1;break;}
      std::array<char,8193> buffer{};auto n=::read(fd.value,buffer.data(),buffer.size());
      if(n<=0||n>8192){result=-1;break;}
      std::string_view raw(buffer.data(),n);auto close=raw.rfind(") ");
      if(close==raw.npos){result=-1;break;}raw.remove_prefix(close+2);
      auto words=Words(raw.substr(0,raw.find('\n')));
      if(words.size()<4){result=-1;break;}
      auto number=[](const std::string& s){long v=-1;auto p=std::from_chars(s.data(),s.data()+s.size(),v);return p.ec==std::errc{}&&p.ptr==s.data()+s.size()?v:-1;};
      if(number(words[2])==leader&&number(words[3])==leader&&words[0]!="Z"&&words[0]!="X")++result;
    }
  }catch(...){result=-1;}
  closedir(dir);return result;
}
// 0 alive, 1 ended but UNREAPED, -1 no demonstrable child relationship.
int Ended(pid_t pid) noexcept{
  siginfo_t info{};unsigned intr=0;
  while(::waitid(P_PID,pid,&info,WEXITED|WNOHANG|WNOWAIT)<0){
    if(errno==EINTR&&++intr<=64)continue;
    return -1;
  }return info.si_pid?1:0;
}
Process RunLinux(const std::vector<std::string>& argv,
                 const std::map<std::string,std::string>& environment,
                 const std::filesystem::path& working_directory,
                 const std::filesystem::path& stdio_log, unsigned timeout,
                 std::span<const OwnedProcessFileLimit> limits){
  // Everything allocating is constructed before fork; child performs only
  // async-signal-safe syscalls before execve. Explicit environment, no shell.
  std::vector<char*> args;for(const auto& s:argv)args.push_back(const_cast<char*>(s.c_str()));args.push_back(nullptr);
  std::vector<std::string> envstrings;for(const auto& [k,v]:environment)envstrings.push_back(k+"="+v);
  std::vector<char*> env;for(auto& s:envstrings)env.push_back(s.data());env.push_back(nullptr);
  const auto cwd=working_directory.string();
  Fd log(::open(stdio_log.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
  Fd input(::open("/dev/null",O_RDONLY|O_CLOEXEC));
  Require(log.value>=0&&input.value>=0,"stdio creation failed");
  // A caller may have closed 0/1/2. Keep both sources above the destination
  // range before dup2, otherwise the first redirect can destroy the second.
  Fd log_source(fcntl(log.value,F_DUPFD_CLOEXEC,3));
  Fd input_source(fcntl(input.value,F_DUPFD_CLOEXEC,3));
  Require(log_source.value>=3&&input_source.value>=3,"stdio source normalization failed");
  log=std::move(log_source);input=std::move(input_source);
  Process p;p.status="exited";
  CaptureSignals signals;
  auto finish=[&]() noexcept {signals.Finish(p);return p;};
  const auto start=Clock::now();const pid_t pid=::fork();Require(pid>=0,"capture fork failed");
  if(pid==0){
    if(!signals.Child())_exit(126);
    if(setsid()<0||chdir(cwd.c_str())<0)_exit(126);
    umask(0077);
    if(dup2(input.value,0)<0||dup2(log.value,1)<0||dup2(log.value,2)<0)_exit(126);
    if(fcntl(0,F_SETFD,0)<0||fcntl(1,F_SETFD,0)<0||fcntl(2,F_SETFD,0)<0)_exit(126);
#if defined(SYS_close_range)
    if(syscall(SYS_close_range,3u,~0u,0u)<0)_exit(126);
#else
    _exit(126);
#endif
    execve(args[0],args.data(),env.data());_exit(127);
  }
  const bool signal_setup=signals.Parent();
  // No exception can leave this scope without the retained-leader cleanup.
  try {
    for(;;){
      if(!signal_setup){p.status="signal_setup_failed";break;}
      if(signals.Cancelled()){p.status="cancelled";break;}
      int ended=Ended(pid);if(ended<0){p.status="ownership_or_reap_failed";break;}if(ended)break;
      if(Clock::now()-start>=std::chrono::seconds(timeout)){p.status="timeout";break;}
      if(Oversized(limits)){p.status="evidence_limit";break;}
      Pause();
    }
  }catch(...){p.status="supervision_error";}
  int ended=Ended(pid);
  if(ended<0){p.cleanup=true;p.status="ownership_or_reap_failed";return finish();}
  int members=Members(pid);
  if(members<0)p.status="census_failed";
  p.cleanup=!ended||members!=0;
  if(p.cleanup){
    for(auto [signal,seconds]:{std::pair{SIGTERM,1},std::pair{SIGKILL,3}}){
      if(Ended(pid)<0){p.status="ownership_or_reap_failed";return finish();}
      if(::kill(-pid,signal)<0&&errno!=ESRCH)p.status="signal_failed";
      // Before setsid runs the group may not exist yet. The unreaped direct
      // child is also ours; signal it explicitly under the same ownership.
      if(Ended(pid)<0){p.status="ownership_or_reap_failed";return finish();}
      if(::kill(pid,signal)<0&&errno!=ESRCH)p.status="signal_failed";
      const auto until=Clock::now()+std::chrono::seconds(seconds);
      do {
        ended=Ended(pid);if(ended<0){p.status="ownership_or_reap_failed";return finish();}
        members=Members(pid);if(members<0)p.status="census_failed";
        if(ended&&members==0)break;
        Pause();
      }while(Clock::now()<until);
      if(ended&&members==0)break;
    }
  }
  members=Members(pid);p.leftovers=members!=0;ended=Ended(pid);
  if(ended!=1){p.status=ended<0?"ownership_or_reap_failed":"cleanup_failed";p.cleanup=true;return finish();}
  // End all discovery/group signals BEFORE waitpid can release the PID.
  int status=0;unsigned intr=0;pid_t reaped;
  do {reaped=waitpid(pid,&status,WNOHANG);}while(reaped<0&&errno==EINTR&&++intr<=64);
  if(reaped!=pid){p.status="ownership_or_reap_failed";p.cleanup=true;return finish();}
  p.has_code=WIFEXITED(status)||WIFSIGNALED(status);
  p.returncode=WIFEXITED(status)?WEXITSTATUS(status):WIFSIGNALED(status)?-WTERMSIG(status):0;
  return finish();
}

#endif
}  // namespace

OwnedProcessResult RunOwnedProcess(
    const std::vector<std::string>& argv,
    const std::map<std::string,std::string>& environment,
    const std::filesystem::path& working_directory,
    const std::filesystem::path& stdio_log,unsigned timeout_seconds,
    std::span<const OwnedProcessFileLimit> limits) {
  // One definition shared by capture and every offline-worker caller.
  static std::atomic_flag active=ATOMIC_FLAG_INIT;
  Require(!active.test_and_set(),"owned worker already active");
  struct Release {std::atomic_flag& flag;~Release(){flag.clear();}} release{active};
  Validate(argv,environment,working_directory,stdio_log,timeout_seconds,limits);
#if defined(__linux__)
  struct sigaction action{};
  Require(sigaction(SIGCHLD,nullptr,&action)==0&&action.sa_handler==SIG_DFL&&
    !(action.sa_flags&SA_NOCLDWAIT),"exclusive default child reaping required");
  return RunLinux(argv,environment,working_directory,stdio_log,timeout_seconds,limits);
#else
  throw OwnedProcessFailure{"owned worker requires Linux"};
#endif
}
}  // namespace thps::launcher::internal
