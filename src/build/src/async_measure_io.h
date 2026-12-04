// native_async_measure_io: the measurement files' writes, moved off the frame threads.
//
// The Deck's /home is ext4 with the default 5 s journal commit. Each commit briefly locks the running transaction, and a write()
// that has to start a journal handle then (an append grows the file: i_size and mtime are journalled) sleeps until the commit lets
// go - 15-35 ms on the Deck. The measurement files were written straight from the frame threads: the presenter's per-present
// "native Vulkan presentation" line with an fflush (stdout is the run's stdio.log), shown.csv's stdio buffer, present.csv's fflush every
// 32 presents and the walk thread's worker.csv fflush every 64 rows. So once a commit (every ~5.016 s: 5 s plus the commit) one of
// them slept inside a frame: a 25-45 ms window step, compose or walk, the periodic stall of scoping note sections 37 / 38.
//
// With the switch on, those streams are stdio FILEs over fopencookie whose write callback only appends to a memory buffer; one
// background thread (thps-measureio) hands the buffers to write() every 250 ms or at 256 KiB. The frame threads take a short mutex and
// copy bytes; only the background thread can sleep in the journal. The bytes and their order per file are unchanged. At exit
// (std::atexit) what is pending is written and later writes (the exit flush of the FILE buffers) go straight to the fd.
#pragma once

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace thps::async_io {

struct Sink {
  int fd = -1;
  std::string pending;
};

inline void WriteAll(int fd, const char* data, std::size_t size) {
  while (size != 0) {
    const ssize_t n = ::write(fd, data, size);
    if (n < 0) {
      if (errno == EINTR) continue;
      return;
    }
    data += n;
    size -= std::size_t(n);
  }
}

class Writer {
 public:
  static Writer& Get() {
    // Leaked on purpose: the FILEs it serves are flushed by the C library after static destructors may have run.
    static Writer* writer = [] {
      auto* w = new Writer();
      std::atexit([] { Get().DrainAndGoSynchronous(); });
      return w;
    }();
    return *writer;
  }

  Sink* Add(int fd) {
    std::lock_guard lock(mutex_);
    auto* sink = new Sink();
    sink->fd = fd;
    sinks_.push_back(sink);
    if (!thread_.joinable() && !synchronous_) {
      thread_ = std::thread([this] { Run(); });
      pthread_setname_np(thread_.native_handle(), "thps-measureio");
      thread_.detach();
    }
    return sink;
  }

  void Append(Sink* sink, const char* data, std::size_t size) {
    std::lock_guard lock(mutex_);
    if (synchronous_) {
      WriteAll(sink->fd, data, size);
      return;
    }
    sink->pending.append(data, size);
    if (sink->pending.size() >= kWakeBytes) wake_.notify_one();
  }

  void DrainAndGoSynchronous() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return !writing_; });   // a batch the thread swapped out goes first: per file the order is kept
    synchronous_ = true;
    for (auto* sink : sinks_) {
      WriteAll(sink->fd, sink->pending.data(), sink->pending.size());
      sink->pending.clear();
    }
  }

 private:
  static constexpr std::size_t kWakeBytes = 256u << 10;

  void Run() {
    std::vector<std::pair<int, std::string>> out;
    std::unique_lock lock(mutex_);
    while (!synchronous_) {
      wake_.wait_for(lock, std::chrono::milliseconds(250));
      out.clear();
      for (auto* sink : sinks_) {
        if (sink->pending.empty()) continue;
        out.emplace_back(sink->fd, std::string());
        out.back().second.swap(sink->pending);
      }
      if (out.empty()) continue;
      writing_ = true;
      lock.unlock();
      for (auto& [fd, bytes] : out) WriteAll(fd, bytes.data(), bytes.size());
      lock.lock();
      writing_ = false;
      idle_.notify_all();
    }
  }

  std::mutex mutex_;
  std::condition_variable wake_, idle_;
  std::vector<Sink*> sinks_;
  bool synchronous_ = false, writing_ = false;
  std::thread thread_;
};

inline ssize_t CookieWrite(void* cookie, const char* data, std::size_t size) {
  Writer::Get().Append(static_cast<Sink*>(cookie), data, size);
  return ssize_t(size);
}

inline int CookieClose(void*) { return 0; }   // the fd stays open: a late exit flush may still reach it

#if defined(_WIN32)
// Windows: no fopencookie. native_async_measure_io is a measurement flag (never in a player's launch.args); here the files are written
// synchronously, as with async off, and stdout lines go straight to stdout.
inline std::FILE* OpenForWrite(const char* path, bool) { return std::fopen(path, "w"); }
inline void StdoutLine(const char* line, std::size_t size) {
  std::fwrite(line, 1, size, stdout);
}
#else
#if defined(__APPLE__)
// BSD funopen: the same write / close callbacks with int sizes.
inline int FunopenWrite(void* cookie, const char* data, int size) {
  return int(CookieWrite(cookie, data, std::size_t(size)));
}
#endif

// A FILE whose writes go through the background writer to fd (which it takes over).
inline std::FILE* StreamOnFd(int fd) {
  if (fd < 0) return nullptr;
#if defined(__APPLE__)
  std::FILE* file = ::funopen(Writer::Get().Add(fd), nullptr, &FunopenWrite, nullptr, &CookieClose);
#else
  cookie_io_functions_t io{};
  io.write = &CookieWrite;
  io.close = &CookieClose;
  std::FILE* file = ::fopencookie(Writer::Get().Add(fd), "w", io);
#endif
  if (file != nullptr) std::setvbuf(file, nullptr, _IOFBF, 64u << 10);
  return file;
}

// std::fopen(path, "w") when async is false; else the same file (created / truncated) behind the background writer.
inline std::FILE* OpenForWrite(const char* path, bool async) {
  if (!async) return std::fopen(path, "w");
  return StreamOnFd(::open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
}

// The process's stdout (fd 1, duplicated) behind the background writer: for a per-present line the presenter would otherwise fflush.
inline void StdoutLine(const char* line, std::size_t size) {
  static Sink* sink = Writer::Get().Add(::fcntl(1, F_DUPFD_CLOEXEC, 3));
  if (sink->fd >= 0) Writer::Get().Append(sink, line, size);
}

#endif

}  // namespace thps::async_io
