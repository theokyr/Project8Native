#pragma once

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace thps8::restart_request {

inline constexpr std::string_view kLegacyTicketMagic = "thps-p8-restart-v1\n";
inline constexpr std::string_view kTicketMagic = "thps-p8-request-v2\n";

enum class RequestKind {
  RestartGame,
  OpenProfiles,
};

// Publishes the launcher's one-shot restart request with an atomic replace.
// The launcher creates the empty ticket and supplies its nonce to the child;
// ordinary launches have neither capability and therefore fail closed.
[[nodiscard]] bool Publish(const std::filesystem::path &ticket,
                           std::string_view nonce,
                           RequestKind kind = RequestKind::RestartGame) noexcept;
[[nodiscard]] bool Withdraw(const std::filesystem::path &ticket,
                            std::string_view nonce) noexcept;

struct TicketIdentity {
  std::filesystem::path path;
  std::string nonce;
};

class PendingTicket final {
 public:
  [[nodiscard]] bool Arm(TicketIdentity identity) noexcept;
  [[nodiscard]] std::optional<TicketIdentity> Take() noexcept;

 private:
  std::mutex mutex_;
  std::optional<TicketIdentity> identity_;
};

}  // namespace thps8::restart_request
