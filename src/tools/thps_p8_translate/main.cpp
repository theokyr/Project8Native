// thps_p8_translate: the first-launch step that turns the player's own disc into the native renderer's translated shader set.
//
// From DATA/FXFILES/MaterialLibrary.bin.xen it generates every bound / unpatched vertex program and every pixel program
// (programs.cpp, a port of bound_vertex_programs.py), then translates each (vertex, pixel, ps_param_gen) row of the pair recipe
// in this process with the same code as thp8-shader-translator --pair --native-abi (shader_translator/main.cpp, included below).
// No subprocess per pair, no spirv-val, no Python. See README.md for the protocol, exit codes and cancel semantics.
#define THP8_TRANSLATOR_NO_MAIN 1
#include "../shader_translator/main.cpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <unistd.h>
#include <csignal>
#include <map>
#include <mutex>
#include <sys/resource.h>
#include <thread>
#include <unordered_map>

#include "programs.h"

namespace {

// Exit codes (README.md): the launcher maps these to sentences.
enum Exit { kOk = 0, kUsage = 1, kInput = 2, kTranslate = 3, kWrite = 4, kCancelled = 5 };

std::atomic<bool> g_cancel{false};
extern "C" void OnSignal(int) { g_cancel.store(true); }

struct Options {
  std::string game_data, recipe, output, manifest, report, emit_corpus;
  unsigned workers = 0;
  int nice_level = 0;
  bool no_dedupe = false;
};

struct Row { uint64_t vertex, pixel; int gen; std::string vertex_text, pixel_text; };

struct Failure : std::runtime_error {
  Exit code;
  Failure(Exit c, const std::string& what) : std::runtime_error(what), code(c) {}
};

std::vector<uint8_t> ReadAll(const std::string& path, const char* what) {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) throw Failure(kInput, std::string("cannot read ") + what + ": " + path);
  const auto size = stream.tellg();
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  stream.seekg(0);
  if (!stream.read(reinterpret_cast<char*>(bytes.data()), size)) throw Failure(kInput, std::string("short read of ") + what);
  return bytes;
}

bool ParseHex16(const std::string& text, uint64_t& out) {
  if (text.size() != 16) return false;
  out = 0;
  for (char c : text) {
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) return false;
    out = out << 4 | uint64_t(v);
  }
  return true;
}

std::vector<Row> ReadRecipe(const std::string& path) {
  const auto bytes = ReadAll(path, "recipe");
  std::string text(bytes.begin(), bytes.end());
  std::vector<Row> rows;
  size_t pos = 0;
  bool header = true;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (header) {
      if (line != "vertex_hash\tpixel_hash\tparam_gen") throw Failure(kInput, "unexpected recipe header");
      header = false;
      continue;
    }
    if (line.empty()) continue;
    const size_t t1 = line.find('\t'), t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
    Row row{};
    char* tail = nullptr;
    if (t2 == std::string::npos || !ParseHex16(line.substr(0, t1), row.vertex) ||
        !ParseHex16(line.substr(t1 + 1, t2 - t1 - 1), row.pixel))
      throw Failure(kInput, "malformed recipe row: " + line);
    const std::string gen = line.substr(t2 + 1);
    row.gen = static_cast<int>(std::strtol(gen.c_str(), &tail, 10));
    if (gen.empty() || *tail || row.gen < -1 || row.gen > 15) throw Failure(kInput, "malformed param_gen in recipe row: " + line);
    row.vertex_text = Hex64(row.vertex);   // lowercase, as the file names carry them
    row.pixel_text = Hex64(row.pixel);
    rows.push_back(std::move(row));
  }
  if (header || rows.empty()) throw Failure(kInput, "recipe has no rows");
  return rows;
}

// Output files: create exclusively, remember the name first (so a cancel or error can remove a half-written file), report ENOSPC & co.
// Identical contents (same sha256) are written once and hardlinked: the first worker to reach a digest writes the file, later ones wait
// until it is complete and link() their name to it. Which name owns the data is scheduling-dependent, but a hardlink set is symmetric:
// the partition of names into inodes (and every st_nlink) is a function of the content alone, so it is identical at any worker count.
// If link() fails (EXDEV, no hardlink support, link limit) the file is written as a plain copy; that is logged once.
class OutputSet {
 public:
  OutputSet(std::string dir, bool dedupe) : dir_(std::move(dir)), dedupe_(dedupe) {}
  void Write(const std::string& name, const std::string& data, const std::string& sha) {
    const std::string path = dir_ + "/" + name;
    logical_.fetch_add(data.size());
    {
      std::lock_guard<std::mutex> lock(mutex_);
      created_.push_back(path);   // before the file exists, so cancel removes it whatever happens next
    }
    if (dedupe_) {
      std::unique_lock<std::mutex> lock(mutex_);
      auto it = owners_.find(sha);
      if (it == owners_.end()) {
        owners_.emplace(sha, Owner{path, false, false});
        lock.unlock();
        try {
          Create(path, data);
        } catch (...) {
          lock.lock();
          owners_[sha].failed = true;
          cv_.notify_all();
          throw;
        }
        lock.lock();
        owners_[sha].done = true;
        cv_.notify_all();
        unique_.fetch_add(data.size());
        return;
      }
      cv_.wait(lock, [&] { return it->second.done || it->second.failed; });
      if (it->second.failed) throw Failure(kWrite, "dedupe source for " + path + " failed");
      const std::string target = it->second.path;
      lock.unlock();
      if (::link(target.c_str(), path.c_str()) == 0) {
        linked_files_.fetch_add(1);
        linked_bytes_.fetch_add(data.size());
        return;
      }
      if (!link_warned_.exchange(true))
        std::fprintf(stderr, "thps_p8_translate: hardlink failed (%s); writing plain copies from here on\n", std::strerror(errno));
    }
    Create(path, data);
    unique_.fetch_add(data.size());
  }
  // Cancel/failure: remove every name this run created, real files and links alike (the output directory itself stays, empty).
  void RemoveAll() {
    for (const auto& path : created_) ::unlink(path.c_str());
    created_.clear();
  }
  uint64_t logical_bytes() const { return logical_.load(); }
  uint64_t unique_bytes() const { return unique_.load(); }
  uint64_t linked_files() const { return linked_files_.load(); }
  bool link_fell_back() const { return link_warned_.load(); }

 private:
  struct Owner { std::string path; bool done; bool failed; };
  void Create(const std::string& path, const std::string& data) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) throw Failure(kWrite, "cannot create " + path + ": " + std::strerror(errno));
    size_t done = 0;
    while (done < data.size()) {
      const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) {
        const int err = n < 0 ? errno : EIO;
        ::close(fd);
        throw Failure(kWrite, "cannot write " + path + ": " + std::strerror(err));
      }
      done += size_t(n);
    }
    if (::close(fd) != 0) throw Failure(kWrite, "cannot close " + path + ": " + std::strerror(errno));
  }
  std::string dir_;
  bool dedupe_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::unordered_map<std::string, Owner> owners_;
  std::vector<std::string> created_;
  std::atomic<uint64_t> logical_{0}, unique_{0}, linked_files_{0}, linked_bytes_{0};
  std::atomic<bool> link_warned_{false};
};

void WriteCorpusFile(const std::string& dir, const std::string& name, const thp8::programs::Words& words) {
  std::string bytes(words.size() * 4, '\0');
  for (size_t i = 0; i < words.size(); ++i)   // host-order (little-endian) dwords, as the SDK's dump writes them
    for (int b = 0; b < 4; ++b) bytes[i * 4 + b] = char(words[i] >> (8 * b));
  std::ofstream out(dir + "/" + name, std::ios::binary);
  out.write(bytes.data(), std::streamsize(bytes.size()));
  if (!out) throw Failure(kWrite, "cannot write " + dir + "/" + name);
}

struct Stats {
  std::atomic<size_t> done{0};
  std::mutex mutex;
  std::map<std::string, std::string> sha;   // file name -> sha256, sorted
  std::vector<std::string> unavailable;
  std::vector<std::string> refused;
};

int Main(const Options& o) {
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  const auto seconds = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double>(b - a).count(); };
  std::printf("phase read\n");
  std::fflush(stdout);
  const auto lib = ReadAll(o.game_data + "/FXFILES/MaterialLibrary.bin.xen", "MaterialLibrary.bin.xen");
  const auto rows = o.emit_corpus.empty() ? ReadRecipe(o.recipe) : std::vector<Row>{};
  const auto library_sha = rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(lib.data()), lib.size()));

  std::printf("phase generate\n");
  std::fflush(stdout);
  const auto corpus = thp8::programs::Generate(lib.data(), lib.size());
  if (corpus.bound.empty() || corpus.pixel.empty())
    throw Failure(kInput, "MaterialLibrary.bin.xen holds no vertex or pixel programs (not the retail library?)");
  const auto t1 = Clock::now();
  std::fprintf(stderr, "generated %zu bound, %zu partial-declaration, %zu unpatched library vertex, %zu pixel programs from %zu containers\n",
               corpus.bound.size(), corpus.partial.size(), corpus.unpatched.size(), corpus.pixel.size(), corpus.containers);

  if (!o.emit_corpus.empty()) {
    std::filesystem::create_directories(o.emit_corpus);
    for (const auto& [h, w] : corpus.bound) WriteCorpusFile(o.emit_corpus, "shader_" + [&] { std::string s = Hex64(h); for (auto& c : s) c = char(std::toupper(c)); return s; }() + ".ucode.bin.vert", w);
    for (const auto& [h, w] : corpus.partial) WriteCorpusFile(o.emit_corpus, "shader_" + [&] { std::string s = Hex64(h); for (auto& c : s) c = char(std::toupper(c)); return s; }() + ".ucode.bin.vert", w);
    for (const auto& [h, w] : corpus.unpatched) WriteCorpusFile(o.emit_corpus, "shader_" + [&] { std::string s = Hex64(h); for (auto& c : s) c = char(std::toupper(c)); return s; }() + ".ucode.bin.vert", w);
    for (const auto& [h, w] : corpus.pixel) WriteCorpusFile(o.emit_corpus, "shader_" + [&] { std::string s = Hex64(h); for (auto& c : s) c = char(std::toupper(c)); return s; }() + ".ucode.bin.frag", w);
    return kOk;
  }

  // The translated set is the pairs the disc can produce; the rest are reported (the runtime's miss path remains the safety net).
  std::vector<const Row*> jobs;
  Stats stats;
  for (const auto& row : rows) {
    const bool vs = corpus.bound.count(row.vertex) || corpus.unpatched.count(row.vertex) || corpus.partial.count(row.vertex);
    const bool ps = row.pixel == 0 || corpus.pixel.count(row.pixel);
    if (vs && ps) jobs.push_back(&row);
    else stats.unavailable.push_back(row.vertex_text + ":" + row.pixel_text);
  }

  std::filesystem::create_directories(o.output);
  if (!std::filesystem::is_empty(o.output)) throw Failure(kInput, "output directory is not empty: " + o.output);
  OutputSet out(o.output, !o.no_dedupe);
  thp8sdk::InitQuietLogging();
  const DeviceProfile profile = DefaultProfile();

  const unsigned workers = o.workers ? o.workers : std::max(1u, std::min(4u, std::thread::hardware_concurrency()));
  std::printf("phase translate\nprogress 0 %zu\n", jobs.size());
  std::fflush(stdout);
  std::atomic<size_t> next{0};
  std::atomic<bool> failed{false};
  std::mutex error_mutex;
  Failure first_error(kOk, "");
  const size_t step = std::max<size_t>(1, jobs.size() / 100);

  const auto find = [&](uint64_t h, bool vertex) -> const thp8::programs::Words* {
    const auto& m = vertex ? corpus.bound : corpus.pixel;
    auto it = m.find(h);
    if (it != m.end()) return &it->second;
    if (vertex) {
      it = corpus.unpatched.find(h);
      if (it != corpus.unpatched.end()) return &it->second;
      it = corpus.partial.find(h);
      if (it != corpus.partial.end()) return &it->second;
    }
    return nullptr;
  };

  const auto work = [&] {
    try {
      for (;;) {
        if (g_cancel.load() || failed.load()) return;
        const size_t i = next.fetch_add(1);
        if (i >= jobs.size()) return;
        const Row& row = *jobs[i];
        const bool null_pixel = row.pixel == 0;
        const Ucode vertex = UcodeFromWords(*find(row.vertex, true));
        const Ucode pixel = null_pixel ? Ucode{} : UcodeFromWords(*find(row.pixel, false));
        PairArtifacts pair;
        try {
          pair = BuildPair(vertex, pixel, null_pixel, true, profile, row.gen < 0 ? UINT32_MAX : uint32_t(row.gen));
        } catch (const std::exception& e) {
          throw Failure(kTranslate, row.vertex_text + ":" + row.pixel_text + ": " + e.what());
        }
        const std::string base = "translated_" + row.vertex_text + "_" + row.pixel_text;
        // .abi last: a pair with an .abi is complete.
        const std::pair<std::string, const std::string*> files[] = {
            {base + ".vert.spv", &pair.vertex_spv}, {base + ".frag.spv", &pair.pixel_spv},
            {base + ".json", &pair.manifest_text}, {base + ".abi", &pair.abi_text}};
        std::vector<std::pair<std::string, std::string>> digests;
        for (const auto& [name, data] : files) {
          std::string sha = rex::crypto::sha256(*data);
          out.Write(name, *data, sha);
          digests.emplace_back(name, std::move(sha));
        }
        {
          std::lock_guard<std::mutex> lock(stats.mutex);
          for (auto& d : digests) stats.sha.insert(std::move(d));
        }
        const size_t done = stats.done.fetch_add(1) + 1;
        if (done % step == 0 || done == jobs.size()) {
          static std::mutex print;
          std::lock_guard<std::mutex> lock(print);
          std::printf("progress %zu %zu\n", done, jobs.size());
          std::fflush(stdout);
        }
      }
    } catch (const Failure& f) {
      failed.store(true);
      std::lock_guard<std::mutex> lock(error_mutex);
      if (first_error.code == kOk) first_error = f;
    } catch (const std::exception& e) {
      failed.store(true);
      std::lock_guard<std::mutex> lock(error_mutex);
      if (first_error.code == kOk) first_error = Failure(kTranslate, e.what());
    }
  };
  std::vector<std::thread> pool;
  for (unsigned w = 0; w < workers; ++w) pool.emplace_back(work);
  for (auto& t : pool) t.join();
  const auto t2 = Clock::now();

  if (first_error.code != kOk) {
    out.RemoveAll();
    std::printf("result error %d\n", int(first_error.code));
    std::fprintf(stderr, "thps_p8_translate: %s\n", first_error.what());
    return first_error.code;
  }
  if (g_cancel.load()) {
    out.RemoveAll();
    std::printf("result cancelled\n");
    return kCancelled;
  }

  // sha256 manifest (name TAB sha256, sorted), the format native_pair_oracle.py writes.
  std::string manifest_text;
  for (const auto& [name, sha] : stats.sha) manifest_text += name + "\t" + sha + "\n";
  const auto manifest_sha = rex::crypto::sha256(manifest_text);
  if (!o.manifest.empty()) {
    std::ofstream m(o.manifest, std::ios::binary);
    m << manifest_text;
    if (!m) throw Failure(kWrite, "cannot write manifest " + o.manifest);
  }
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  if (!o.report.empty()) {
    Json report = {{"schema", "thp8.translate-report/v1"}, {"library_sha256", library_sha},
                   {"recipe_rows", rows.size()}, {"pairs_translated", stats.done.load()}, {"files", stats.sha.size()},
                   {"bytes_written", out.logical_bytes()}, {"bytes_logical", out.logical_bytes()},
                   {"bytes_on_disk", out.unique_bytes()}, {"dedupe", !o.no_dedupe}, {"files_hardlinked", out.linked_files()},
                   {"hardlink_fallback", out.link_fell_back()}, {"manifest_sha256", manifest_sha}, {"workers", workers},
                   {"pairs_without_disc_program", stats.unavailable},
                   {"bound_vertex_programs", corpus.bound.size()}, {"unpatched_library_vertex_programs", corpus.unpatched.size()},
                   {"partial_declaration_vertex_programs", corpus.partial.size()},
                   {"pixel_programs", corpus.pixel.size()}, {"peak_rss_kib", usage.ru_maxrss},
                   {"seconds", {{"generate", seconds(t0, t1)}, {"translate", seconds(t1, t2)}, {"total", seconds(t0, Clock::now())}}}};
    std::ofstream r(o.report, std::ios::binary);
    r << report.dump(1) << "\n";
    if (!r) throw Failure(kWrite, "cannot write report " + o.report);
  }
  std::printf("result ok pairs=%zu files=%zu bytes=%llu unavailable=%zu manifest_sha256=%s\n", stats.done.load(), stats.sha.size(),
              static_cast<unsigned long long>(out.logical_bytes()), stats.unavailable.size(), manifest_sha.c_str());
  for (const auto& u : stats.unavailable) std::printf("unavailable %s\n", u.c_str());
  return kOk;
}

int Usage() {
  std::fputs("usage: thps_p8_translate --game-data DATA_DIR --recipe RECIPE.tsv --output EMPTY_DIR [--workers N] [--nice N]\n"
             "                         [--manifest FILE] [--report FILE] [--no-dedupe]\n"
             "       thps_p8_translate --game-data DATA_DIR --emit-corpus DIR     (program generator only; the unit-test hook)\n", stderr);
  return kUsage;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string_view a(argv[i]);
    if (a == "--no-dedupe") { o.no_dedupe = true; continue; }
    if (i + 1 >= argc) return Usage();
    const std::string value = argv[++i];
    if (a == "--game-data") o.game_data = value;
    else if (a == "--recipe") o.recipe = value;
    else if (a == "--output") o.output = value;
    else if (a == "--manifest") o.manifest = value;
    else if (a == "--report") o.report = value;
    else if (a == "--emit-corpus") o.emit_corpus = value;
    else if (a == "--workers") o.workers = unsigned(std::atoi(value.c_str()));
    else if (a == "--nice") o.nice_level = std::atoi(value.c_str());
    else return Usage();
  }
  if (o.game_data.empty() || (o.emit_corpus.empty() && (o.recipe.empty() || o.output.empty()))) return Usage();
  struct sigaction sa{};
  sa.sa_handler = OnSignal;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGTERM, &sa, nullptr);
  sigaction(SIGINT, &sa, nullptr);
  std::signal(SIGPIPE, SIG_IGN);   // a launcher that closes the progress pipe must not kill the run
  std::signal(SIGXFSZ, SIG_IGN);   // a file-size limit surfaces as a write error (exit 4), not a signal
  if (o.nice_level) (void)!nice(o.nice_level);
  try {
    return Main(o);
  } catch (const Failure& f) {
    std::printf("result error %d\n", int(f.code));
    std::fprintf(stderr, "thps_p8_translate: %s\n", f.what());
    return f.code;
  } catch (const std::exception& e) {
    std::printf("result error %d\n", int(kInput));
    std::fprintf(stderr, "thps_p8_translate: %s\n", e.what());
    return kInput;
  }
}
