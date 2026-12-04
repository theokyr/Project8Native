// Self-recorded first-view seed (first-launch translation plan, owner decision P3: the seed is not shipped; the game records it on the
// player's device). The pure part, with no SDK dependency: the streaming trimmer that turns the writer's raw chunks into what
// profile-analysis/first_view_seed.py `trim --keep-first` writes (byte for byte - tests/native_seed_selfrecord_test.cpp compares them),
// the key chunk that ties a file to a build and a translation set, the strict validator, and the atomic file write.
//
// File = the writer's format (native_scene_draw.cpp, SeedHeader / kChunk*): 16 bytes (magic, record header size, 0), then chunks of
// (u32 kind, u32 size, body). The self-recorded file adds one chunk, kind 5 (key), first; the loader and the python tools skip unknown kinds.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace thps::seed_selfrecord {

constexpr std::uint64_t kMagic = 0x3153564638504854ull;   // "THP8FVS1"
enum : std::uint32_t { kChunkCode = 1, kChunkRecord = 2, kChunkGroup = 3, kChunkTake = 4, kChunkKey = 5 };

inline std::uint32_t Rd32(const std::string& s, std::size_t at) {
  std::uint32_t v = 0;
  std::memcpy(&v, s.data() + at, 4);
  return v;
}
inline std::uint64_t Rd64(const std::string& s, std::size_t at) {
  std::uint64_t v = 0;
  std::memcpy(&v, s.data() + at, 8);
  return v;
}

// The 16-byte file header for a record header of `record_header` bytes.
inline std::string FileHeader(std::uint32_t record_header) {
  std::string h(16, '\0');
  std::memcpy(h.data(), &kMagic, 8);
  std::memcpy(h.data() + 8, &record_header, 4);
  return h;
}
inline std::string KeyChunk(std::string_view key) {
  std::string c;
  const std::uint32_t kind = kChunkKey, size = std::uint32_t(key.size());
  c.append(reinterpret_cast<const char*>(&kind), 4);
  c.append(reinterpret_cast<const char*>(&size), 4);
  c.append(key);
  return c;
}

struct TrimOptions {
  std::uint32_t min_take_ms = 10;   // a level whose first group's take is below this keeps only `keep_n` records a group
  bool keep_first = true;           // the file's first level is judged by its own take too (python --keep-first)
  std::uint32_t keep_n = 8;         // the sentinels (the first eight records)
  std::size_t max_bytes = SIZE_MAX; // the output's size bound: a record that would pass it is dropped (code and group chunks are kept)
  std::size_t key_offset = 0;       // offset of the object key (u64) in a record body: the level signature reads it (0: not used)
};

// Streaming trimmer. Feed() takes the raw chunk stream as the writer produces it (any split); Close(seq) says every take chunk for entries
// up to `seq` has been fed; Drain() moves what is decidable to Output(). The decisions are first_view_seed.py trim's:
//  - a level starts at a group chunk whose same-level byte is 0; its root take is that group's take chunk (0 when it has none), or 0 for the
//    session's first level without keep_first (the first level turns resident only after its entry, so it is never replayed then);
//  - a record of a group whose level's root take is under min_take_ms is kept only among the group's first keep_n;
//  - every other chunk (programs, takes, unknown kinds) is kept; a torn last chunk is dropped.
class Trimmer {
 public:
  Trimmer(std::uint32_t record_header, std::string prologue, TrimOptions options)
      : opt_(options), out_(FileHeader(record_header)) {
    out_ += prologue;
  }
  // Every take of an entry <= seq is final (a group whose own take is missing then has take 0).
  void Close(std::uint64_t seq) { closed_ = std::max(closed_, seq); }
  void CloseAll() { closed_ = UINT64_MAX; }
  void Feed(std::string_view raw) {
    tail_.append(raw);
    std::size_t at = 0;
    while (tail_.size() - at >= 8) {
      const std::uint32_t kind = Rd32(tail_, at), size = Rd32(tail_, at + 4);
      if (tail_.size() - at - 8 < size) break;
      if (kind == kChunkTake && size >= 16) takes_[Rd64(tail_, at + 8)] = Rd64(tail_, at + 16);
      queue_.emplace_back(tail_.substr(at, 8 + std::size_t(size)));
      at += 8 + std::size_t(size);
    }
    tail_.erase(0, at);
  }
  // Skips a file's own 16-byte header: for the offline form, where `raw` is a whole file.
  bool FeedFile(std::string_view file) {
    if (file.size() < 16) return false;
    Feed(file.substr(16));
    return true;
  }
  // Returns true when Output() grew.
  bool Drain() {
    const std::size_t before = out_.size();
    while (!queue_.empty()) {
      const std::string& c = queue_.front();
      const std::uint32_t kind = Rd32(c, 0), size = Rd32(c, 4);
      if (kind == kChunkGroup) {
        const std::uint64_t seq = size >= 8 ? Rd64(c, 8) : 0;
        const bool same = size >= 9 && c[16] != 0;
        if (!same) {
          // A level's first group: its own take decides, so it waits for its take to be final.
          const bool judged = levels_ + 1 > 1 || opt_.keep_first;
          if (judged && seq > closed_) break;
          ++levels_;
          const auto t = takes_.find(seq);
          level_take_ = judged ? (t == takes_.end() ? 0.0 : double(t->second) / 1000.0) : 0.0;
          level_start_ = true;
        }
        root_take_[seq] = level_take_set_or_zero();
        out_ += c;
      } else if (kind == kChunkRecord && size >= 16) {
        const std::uint64_t seq = Rd64(c, 16);   // body offset 8 (SeedHeader.entry_seq)
        if (level_start_ && opt_.key_offset != 0 && size >= opt_.key_offset + 8) level_keys_.push_back(Rd64(c, 8 + opt_.key_offset));
        level_start_ = false;
        const auto r = root_take_.find(seq);
        const double root = r == root_take_.end() ? 0.0 : r->second;
        bool keep = true;
        if (root < double(opt_.min_take_ms)) {
          auto& kept = kept_[seq];
          if (kept >= opt_.keep_n) keep = false;
          else ++kept;
        }
        if (keep && out_.size() + c.size() > opt_.max_bytes) keep = false;
        if (keep) out_ += c;
        else ++dropped_;
      } else {
        out_ += c;
      }
      queue_.pop_front();
    }
    return out_.size() != before;
  }
  const std::string& Output() const { return out_; }
  std::uint64_t dropped() const { return dropped_; }
  std::size_t levels() const { return levels_; }
  // The object keys of each level's first record: the order's signature.
  const std::vector<std::uint64_t>& level_keys() const { return level_keys_; }
  std::size_t queued() const { return queue_.size(); }

 private:
  double level_take_set_or_zero() const { return levels_ == 0 ? 0.0 : level_take_; }
  TrimOptions opt_;
  std::string out_, tail_;
  std::deque<std::string> queue_;
  std::map<std::uint64_t, std::uint64_t> takes_;   // seq -> us
  std::map<std::uint64_t, double> root_take_;      // group seq -> its level's root take (ms)
  std::map<std::uint64_t, std::uint32_t> kept_;
  std::vector<std::uint64_t> level_keys_;
  std::uint64_t closed_ = 0, dropped_ = 0;
  std::size_t levels_ = 0;
  double level_take_ = 0.0;
  bool level_start_ = false;
};

// Whole-file form, the same as `first_view_seed.py trim IN OUT MIN [--keep-first]` (no key chunk, no size bound unless given).
inline std::string TrimSeed(std::string_view file, TrimOptions options) {
  if (file.size() < 16) return {};
  std::uint32_t record_header = 0;
  std::memcpy(&record_header, file.data() + 8, 4);
  Trimmer t(record_header, {}, options);
  t.FeedFile(file);
  t.CloseAll();
  t.Drain();
  // The python keeps the input's first 16 bytes verbatim (its reserved word too).
  std::string out = t.Output();
  std::memcpy(out.data(), file.data(), 16);
  return out;
}

// A self-recorded file is usable only when it is whole: the header's magic and record header size, the key chunk first and equal to `key`,
// and the chunks walking exactly to the end of the file (a torn or truncated file is refused, not read up to the tear).
inline bool Validate(const std::string& file, std::uint32_t record_header, std::string_view key, std::string* why = nullptr) {
  auto no = [&](const char* w) {
    if (why) *why = w;
    return false;
  };
  if (file.size() < 16 + 8) return no("too short");
  if (Rd64(file, 0) != kMagic) return no("bad magic");
  if (Rd32(file, 8) != record_header) return no("record header size differs (another build)");
  std::size_t at = 16;
  bool first = true;
  while (at < file.size()) {
    if (file.size() - at < 8) return no("torn chunk header");
    const std::uint32_t kind = Rd32(file, at), size = Rd32(file, at + 4);
    if (file.size() - at - 8 < size) return no("torn chunk");
    if (first) {
      if (kind != kChunkKey) return no("no key chunk");
      if (std::string_view(file).substr(at + 8, size) != key) return no("key differs (another build or translation set)");
      first = false;
    }
    at += 8 + std::size_t(size);
  }
  return true;
}

// tmp + rename, in the destination's directory (so the rename is atomic on one file system). The tmp file is removed on failure.
inline bool WriteAtomic(const std::filesystem::path& path, std::string_view bytes) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::filesystem::path tmp = path;
  tmp += ".tmp." + std::to_string(::getpid());
  std::FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) return false;
  bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
  ok = std::fflush(f) == 0 && ok;
  ok = std::fclose(f) == 0 && ok;
  if (ok) std::filesystem::rename(tmp, path, ec);
  if (!ok || ec) {
    std::filesystem::remove(tmp, ec);
    return false;
  }
  return true;
}

}  // namespace thps::seed_selfrecord
