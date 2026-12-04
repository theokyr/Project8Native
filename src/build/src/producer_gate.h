#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace thps8::hooks {

// A one-way admission barrier for callbacks which may outlive the object that
// owns their sink.  The sealed bit and in-flight count share one atomic word,
// so shutdown cannot miss a producer between its admission check and count.
class ProducerGate final {
 public:
  class Lease final {
   public:
    Lease() noexcept = default;
    ~Lease();
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    Lease(Lease&& other) noexcept;
    Lease& operator=(Lease&& other) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept {
      return gate_ != nullptr;
    }

   private:
    friend class ProducerGate;
    explicit Lease(ProducerGate* gate) noexcept : gate_(gate) {}
    void Reset() noexcept;
    ProducerGate* gate_ = nullptr;
  };

  [[nodiscard]] Lease TryAcquire() noexcept;
  void SealAndWait() noexcept;
  [[nodiscard]] bool Sealed() const noexcept;

 private:
  static constexpr std::uint64_t kSealed = std::uint64_t{1} << 63;
  static constexpr std::uint64_t kCountMask = ~kSealed;
  void Release() noexcept;

  std::atomic<std::uint64_t> state_{0};
  std::mutex wait_mutex_;
  std::condition_variable wait_cv_;
};

}  // namespace thps8::hooks
