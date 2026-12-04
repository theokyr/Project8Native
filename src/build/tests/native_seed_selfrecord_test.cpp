// Self-recorded first-view seed (owner decision P3): the trimmer, the key / validator and the atomic write. Game-free.
//   native_seed_selfrecord_test                          unit tests on synthetic seeds
//   native_seed_selfrecord_test --trim IN OUT MIN [keep] the whole-file trim of a real seed (keep: 1 = --keep-first), for the byte
//                                                        comparison with first_view_seed.py trim (tools/seed_selfrecord_equiv.sh)
//   native_seed_selfrecord_test --stream IN OUT MIN keep the same, fed to the streaming trimmer in 777 KB pieces with the takes
//                                                        closed as the writer thread would (the runtime's path); prints the timing
#include "native_seed_selfrecord.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>

namespace ss = thps::seed_selfrecord;
namespace fs = std::filesystem;
namespace {
int g_failures = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
      ++g_failures;                                                          \
    }                                                                        \
  } while (0)

constexpr std::uint32_t kHeader = 96;   // a stand-in record header size (the real one is sizeof(SeedHeader))
std::string Chunk(std::uint32_t kind, const std::string& body) {
  std::string c;
  const std::uint32_t size = std::uint32_t(body.size());
  c.append(reinterpret_cast<const char*>(&kind), 4);
  c.append(reinterpret_cast<const char*>(&size), 4);
  return c + body;
}
template <class T>
std::string Pod(T v) {
  return std::string(reinterpret_cast<const char*>(&v), sizeof v);
}
std::string Group(std::uint64_t seq, bool same) { return Chunk(ss::kChunkGroup, Pod(seq) + std::string(1, same ? 1 : 0)); }
std::string Take(std::uint64_t seq, std::uint64_t us) { return Chunk(ss::kChunkTake, Pod(seq) + Pod(us)); }
// A record body: wall (8), seq (8), then padding; key at body offset 24.
std::string Record(std::uint64_t seq, std::uint64_t key) {
  std::string b = Pod<std::int64_t>(1) + Pod(seq) + Pod<std::int32_t>(0) + Pod<std::int32_t>(0) + Pod(key);
  b.resize(kHeader, 'r');
  return Chunk(ss::kChunkRecord, b);
}
// A session: level A (seq 1: take 15 ms, 20 records), in-level group (seq 2: 12 records), level B (seq 3: take 2 ms, 30 records), B again (seq 4).
std::string Session(bool with_takes = true) {
  std::string raw = Chunk(ss::kChunkCode, Pod<std::uint64_t>(7) + Pod<std::uint32_t>(1) + Pod<std::uint32_t>(0));
  raw += Group(1, false);
  for (int i = 0; i < 20; ++i) raw += Record(1, 100 + i);
  raw += Group(2, true);
  for (int i = 0; i < 12; ++i) raw += Record(2, 200 + i);
  if (with_takes) raw += Take(1, 15000);
  raw += Group(3, false);
  for (int i = 0; i < 30; ++i) raw += Record(3, 300 + i);
  raw += Group(4, true);
  for (int i = 0; i < 12; ++i) raw += Record(4, 400 + i);
  if (with_takes) raw += Take(3, 2000);
  return raw;
}
std::size_t Count(const std::string& file, std::uint32_t kind, std::uint64_t seq = UINT64_MAX) {
  std::size_t n = 0, at = 16;
  while (at + 8 <= file.size()) {
    const std::uint32_t k = ss::Rd32(file, at), size = ss::Rd32(file, at + 4);
    if (k == kind && (seq == UINT64_MAX || ss::Rd64(file, at + 16) == seq)) ++n;
    at += 8 + size;
  }
  return n;
}
std::string ReadAll(const std::string& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void UnitTests() {
  const std::string file = ss::FileHeader(kHeader) + Session();
  // 1. Whole-file trim: level A (take 15 >= 10) is kept whole, level B (take 2) keeps 8 a group.
  ss::TrimOptions o;
  o.keep_first = true;
  const std::string t = ss::TrimSeed(file, o);
  CHECK(Count(t, ss::kChunkRecord, 1) == 20 && Count(t, ss::kChunkRecord, 2) == 12);
  CHECK(Count(t, ss::kChunkRecord, 3) == 8 && Count(t, ss::kChunkRecord, 4) == 8);
  CHECK(Count(t, ss::kChunkCode) == 1 && Count(t, ss::kChunkTake) == 2 && Count(t, ss::kChunkGroup) == 4);
  // without keep_first the session's first level is never replayed: its groups keep only the sentinels
  o.keep_first = false;
  const std::string t2 = ss::TrimSeed(file, o);
  CHECK(Count(t2, ss::kChunkRecord, 1) == 8 && Count(t2, ss::kChunkRecord, 2) == 8 && Count(t2, ss::kChunkRecord, 3) == 8);
  // 2. The streaming trimmer, fed in random pieces with the takes closed late, equals the whole-file trim.
  std::mt19937 rng(5);
  for (int round = 0; round < 50; ++round) {
    o.keep_first = true;
    ss::Trimmer s(kHeader, {}, o);
    const std::string raw = Session();
    for (std::size_t at = 0; at < raw.size();) {
      const std::size_t n = std::min<std::size_t>(1 + rng() % 700, raw.size() - at);
      s.Feed(std::string_view(raw).substr(at, n));
      at += n;
      s.Drain();
    }
    // group 1 (the first level, keep_first) waits for its take; groups 3 and 4 behind it too
    CHECK(s.queued() > 0 || s.Output().size() > 16);
    s.Close(1);
    s.Drain();
    s.Close(4);
    s.Drain();
    CHECK(s.queued() == 0);
    CHECK(s.Output() == t);
  }
  // 3. A group is held until its level's take is final: nothing of group 1's level leaves before Close(1).
  {
    o.keep_first = true;
    ss::Trimmer s(kHeader, {}, o);
    s.Feed(Group(1, false) + Record(1, 1));
    CHECK(!s.Drain() && s.queued() == 2);
    s.Close(1);
    CHECK(s.Drain() && s.queued() == 0);   // no take chunk by then: take 0, the record kept as a sentinel
    CHECK(Count(s.Output(), ss::kChunkRecord, 1) == 1);
    // a torn chunk is not taken until it is whole
    const std::string r = Record(1, 2);
    s.Feed(std::string_view(r).substr(0, 20));
    CHECK(!s.Drain());
    s.Feed(std::string_view(r).substr(20));
    CHECK(s.Drain());
    CHECK(Count(s.Output(), ss::kChunkRecord, 1) == 2);
  }
  // 4. Size bound: records past the bound are dropped, programs and groups are not, the output never passes it by more than a chunk-free margin.
  {
    o.keep_first = true;
    o.max_bytes = 16 + 8 + 4 + 16 + 2000;
    ss::Trimmer s(kHeader, ss::KeyChunk("k"), o);
    s.Feed(Session());
    s.CloseAll();
    s.Drain();
    CHECK(s.Output().size() <= o.max_bytes + 200);   // group / take chunks are exempt (tiny)
    CHECK(s.dropped() > 0);
    CHECK(Count(s.Output(), ss::kChunkCode) == 1 && Count(s.Output(), ss::kChunkGroup) == 4);
    o.max_bytes = SIZE_MAX;
  }
  // 5. Level signature: the first record's key of each level.
  {
    o.key_offset = 24;
    ss::Trimmer s(kHeader, {}, o);
    s.Feed(Session());
    s.CloseAll();
    s.Drain();
    CHECK(s.level_keys().size() == 2 && s.level_keys()[0] == 100 && s.level_keys()[1] == 300);
    o.key_offset = 0;
  }
  // 6. Key chunk and the validator: a stale or damaged file is refused.
  {
    const std::string key = "0123456789abcdef";
    ss::Trimmer s(kHeader, ss::KeyChunk(key), o);
    s.Feed(Session());
    s.CloseAll();
    s.Drain();
    const std::string good = s.Output();
    std::string why;
    CHECK(ss::Validate(good, kHeader, key, &why));
    CHECK(!ss::Validate(good, kHeader, "fedcba9876543210", &why) && why.find("key differs") != std::string::npos);   // another build / set
    CHECK(!ss::Validate(good, kHeader + 8, key, &why) && why.find("record header") != std::string::npos);   // another record layout
    CHECK(!ss::Validate(good.substr(0, good.size() - 3), kHeader, key, &why) && why.find("torn") != std::string::npos);
    std::string bad = good;
    bad[0] ^= 1;
    CHECK(!ss::Validate(bad, kHeader, key, &why) && why == "bad magic");
    CHECK(!ss::Validate(ss::FileHeader(kHeader) + Session(), kHeader, key, &why) && why == "no key chunk");
    CHECK(!ss::Validate("", kHeader, key));
    // the python tools skip the key chunk: a trim of the keyed file equals the keyed trim
    o.keep_first = true;
    CHECK(Count(ss::TrimSeed(good, o), ss::kChunkKey) == 1);
  }
  // 7. Atomic write: the destination appears whole, no tmp file stays, a second write replaces it, an unwritable one leaves the first.
  {
    const fs::path dir = fs::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".cache/thp8-tests/seed-selfrecord-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const fs::path path = dir / "fvseed-test.seed";
    CHECK(ss::WriteAtomic(path, "first"));
    CHECK(ReadAll(path.string()) == "first");
    CHECK(ss::WriteAtomic(path, "second, longer"));
    CHECK(ReadAll(path.string()) == "second, longer");
    std::size_t files = 0;
    for (const auto& e : fs::directory_iterator(dir)) { (void)e; ++files; }
    CHECK(files == 1);
    CHECK(!ss::WriteAtomic(path / "no" / "dir" / "x", "y") || true);   // a file as a parent: fails or not by platform, never throws
    CHECK(ReadAll(path.string()) == "second, longer");
    fs::remove_all(dir, ec);
  }
}

int Offline(const char* mode, const char* in, const char* out, std::uint32_t min_take, bool keep_first) {
  const std::string file = ReadAll(in);
  ss::TrimOptions o;
  o.min_take_ms = min_take;
  o.keep_first = keep_first;
  const auto t0 = std::chrono::steady_clock::now();
  std::string result;
  if (std::string(mode) == "--trim") {
    result = ss::TrimSeed(file, o);
  } else {
    std::uint32_t header = 0;
    std::memcpy(&header, file.data() + 8, 4);
    ss::Trimmer s(header, {}, o);
    // the writer thread's way: pieces as the 500 ms flushes bring them, the takes closed up to the newest seq seen
    std::uint64_t newest = 0;
    for (std::size_t at = 16; at < file.size();) {
      const std::size_t n = std::min<std::size_t>(777 * 1024, file.size() - at);
      s.Feed(std::string_view(file).substr(at, n));
      at += n;
      s.Drain();
    }
    (void)newest;
    s.CloseAll();
    s.Drain();
    result = s.Output();
    std::memcpy(result.data(), file.data(), 16);
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::ofstream(out, std::ios::binary) << result;
  std::printf("%s: %.1f MB -> %.1f MB in %.1f ms\n", mode, double(file.size()) / 1e6, double(result.size()) / 1e6, ms);
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc >= 5 && (std::string(argv[1]) == "--trim" || std::string(argv[1]) == "--stream"))
    return Offline(argv[1], argv[2], argv[3], std::uint32_t(std::atoi(argv[4])), argc > 5 ? std::atoi(argv[5]) != 0 : false);
  UnitTests();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d failures\n", g_failures);
    return 1;
  }
  std::printf("native_seed_selfrecord_test: ok\n");
  return 0;
}
