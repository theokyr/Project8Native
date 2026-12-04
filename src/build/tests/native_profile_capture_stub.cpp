// Authored native process/evidence fixture. NO SDK, GPU, shader or game code.
// Root builds/runs this executable; never ship it as a qualified title bundle.
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {
constexpr char kMarker[] =
    "shader-profile-only: version=1 profile_exported=true "
    "guest_module_loaded=false guest_module_prepared=false guest_resumed=false "
    "external_sdk_receipt_required=true termination=bounded_process_exit";

bool WriteExclusive(const std::string& path, const std::string& body) {
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) return false;
  size_t done = 0;
  while (done < body.size()) {
    auto count = write(fd, body.data() + done, body.size() - done);
    if (count <= 0) { close(fd); return false; }
    done += static_cast<size_t>(count);
  }
  bool ok = fsync(fd) == 0;
  return close(fd) == 0 && ok;
}
}  // namespace

int main(int argc, char** argv) {
  // Root-only descriptor regression: preserve this owned PID across exec while
  // presenting the native outer capturer with closed standard descriptors.
  if (argc >= 3 && std::string(argv[1]) == "--contract-close-stdio-exec") {
    close(0); close(1); close(2);
    execv(argv[2], argv + 2);
    return 127;
  }
  std::string output, log;
  for (int i = 1; i < argc; ++i) {
    const std::string arg(argv[i]);
    constexpr char profile_prefix[] = "--vulkan_shader_profile_output=";
    constexpr char log_prefix[] = "--log_file=";
    if (arg.rfind(profile_prefix, 0) == 0) output = arg.substr(sizeof(profile_prefix) - 1);
    if (arg.rfind(log_prefix, 0) == 0) log = arg.substr(sizeof(log_prefix) - 1);
  }
  const char* folder = std::getenv("XDG_CONFIG_HOME");
  const char* language = std::getenv("LANG");
  if (!folder || !language || output.empty() || log.empty()) return 2;
  const std::string mode(language);
  if (mode != "contract-valid" && mode != "contract-malformed" &&
      mode != "contract-wrong-flags" && mode != "contract-missing-marker" &&
      mode != "contract-timeout" && mode != "contract-live-descendant") return 2;
  std::ifstream input(std::string(folder) + "/profile-template.json", std::ios::binary);
  std::string profile(65537, '\0');
  input.read(profile.data(), static_cast<std::streamsize>(profile.size()));
  profile.resize(static_cast<size_t>(input.gcount()));
  if (profile.empty() || profile.size() > 65536 || input.bad()) return 2;
  if (mode == "contract-malformed") profile = "{}\n";
  if (mode == "contract-wrong-flags") {
    const std::string expected = "\"constants_dynamic_offsets\":true";
    const auto at = profile.find(expected);
    if (at == std::string::npos) return 2;
    profile.replace(at, expected.size(), "\"constants_dynamic_offsets\":false");
  }
  if (!WriteExclusive(output, profile)) return 2;
  const std::string marker = mode == "contract-missing-marker"
      ? "synthetic fixture deliberately omits readiness marker" : kMarker;
  if (!WriteExclusive(log, marker + "\n")) return 2;
  std::cout << marker << '\n' << std::flush;
  if (mode == "contract-timeout") {
    std::cout << "synthetic-profile-contract: timeout-reached pid=" << getpid() << '\n' << std::flush;
    for (;;) pause();  // Root-owned outer supervisor must enforce its deadline.
  }
  if (mode == "contract-live-descendant") {
    int barrier[2];
    if (pipe(barrier) != 0) return 2;
    const pid_t child = fork();
    if (child < 0) return 2;
    if (!child) {
      close(barrier[0]);
      signal(SIGTERM, SIG_IGN);  // Prove TERM grace followed by group KILL.
      std::cout << "synthetic-profile-contract: descendant-ready pid=" << getpid() << '\n' << std::flush;
      if (write(barrier[1], "R", 1) != 1) _exit(2);
      close(barrier[1]);
      for (;;) pause();
    }
    close(barrier[1]);
    char ready = 0;
    const auto count = read(barrier[0], &ready, 1);
    close(barrier[0]);
    if (count != 1 || ready != 'R') return 2;
  }
  return 0;
}
