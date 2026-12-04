#include "restart_request.h"

#include <fstream>
#include <system_error>

#ifdef __linux__
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace thps8::restart_request {
namespace {

bool ValidNonce(std::string_view nonce) {
  if (nonce.size() != 32)
    return false;
  for (const char value : nonce) {
    if (!((value >= '0' && value <= '9') ||
          (value >= 'a' && value <= 'f')))
      return false;
  }
  return true;
}

std::string_view RequestName(RequestKind kind) {
  switch (kind) {
    case RequestKind::RestartGame:
      return "restart-game";
    case RequestKind::OpenProfiles:
      return "open-profiles";
  }
  return {};
}

bool ValidPublishedPayload(std::string_view contents,
                           std::string_view nonce) {
  if (contents == std::string(kLegacyTicketMagic) + std::string(nonce) + "\n")
    return true;
  const std::string prefix =
      std::string(kTicketMagic) + std::string(nonce) + "\n";
  if (!contents.starts_with(prefix))
    return false;
  const std::string_view action = contents.substr(prefix.size());
  return action == "restart-game\n" || action == "open-profiles\n";
}

#ifdef __linux__
bool ValidTicketPath(const std::filesystem::path &ticket) {
  std::error_code error;
  const auto temp = std::filesystem::temp_directory_path(error);
  const auto filename = ticket.filename().string();
  constexpr std::string_view prefix = "thps-p8-restart-";
  return !error && ticket.is_absolute() &&
         ticket.parent_path().lexically_normal() == temp.lexically_normal() &&
         filename.size() == prefix.size() + 32 &&
         filename.starts_with(prefix) &&
         ValidNonce(std::string_view(filename).substr(prefix.size()));
}

bool ValidExistingTicket(const std::filesystem::path &ticket,
                         std::optional<std::uintmax_t> exact_size) {
  struct stat metadata {};
  return ValidTicketPath(ticket) && ::lstat(ticket.c_str(), &metadata) == 0 &&
         S_ISREG(metadata.st_mode) && metadata.st_uid == ::geteuid() &&
         (metadata.st_mode & 0777) == 0600 &&
         (!exact_size || static_cast<std::uintmax_t>(metadata.st_size) ==
                             *exact_size);
}
#endif

}  // namespace

bool Publish(const std::filesystem::path &ticket,
             std::string_view nonce, RequestKind kind) noexcept {
  try {
    if (ticket.empty() || !ticket.is_absolute() || !ValidNonce(nonce))
      return false;

#ifndef __linux__
    return false;
#else
    if (!ValidExistingTicket(ticket, 0))
      return false;

    auto temporary = ticket;
    temporary += ".write-";
    temporary += nonce;
    const std::string_view request_name = RequestName(kind);
    if (request_name.empty())
      return false;
    const std::string payload = std::string(kTicketMagic) +
        std::string(nonce) + "\n" + std::string(request_name) + "\n";
    const int fd = ::open(temporary.c_str(),
                          O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                          0600);
    if (fd < 0)
      return false;
    std::size_t offset = 0;
    bool written = true;
    while (offset < payload.size()) {
      const auto count = ::write(fd, payload.data() + offset,
                                 payload.size() - offset);
      if (count > 0) {
        offset += static_cast<std::size_t>(count);
      } else if (count < 0 && errno == EINTR) {
        continue;
      } else {
        written = false;
        break;
      }
    }
    if (written && ::fsync(fd) != 0)
      written = false;
    if (::close(fd) != 0)
      written = false;
    if (!written) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      return false;
    }

    std::error_code error;
    std::filesystem::rename(temporary, ticket, error);
    if (error) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      return false;
    }
    return true;
#endif
  } catch (...) {
    return false;
  }
}

bool PendingTicket::Arm(TicketIdentity identity) noexcept {
  try {
    std::lock_guard lock(mutex_);
    if (identity_)
      return false;
    identity_ = std::move(identity);
    return true;
  } catch (...) {
    return false;
  }
}

std::optional<TicketIdentity> PendingTicket::Take() noexcept {
  try {
    std::lock_guard lock(mutex_);
    auto identity = std::move(identity_);
    identity_.reset();
    return identity;
  } catch (...) {
    return std::nullopt;
  }
}

bool Withdraw(const std::filesystem::path &ticket,
              std::string_view nonce) noexcept {
  try {
    if (ticket.empty() || !ValidNonce(nonce))
      return false;
#ifndef __linux__
    return false;
#else
    if (!ValidExistingTicket(ticket, std::nullopt))
      return false;
    std::error_code error;
    if (std::filesystem::file_size(ticket, error) > 128 || error)
      return false;
    std::ifstream input(ticket, std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>(input), {}};
    if (input.bad() ||
        !ValidPublishedPayload(contents, nonce))
      return false;
    return std::filesystem::remove(ticket, error) && !error;
#endif
  } catch (...) {
    return false;
  }
}

}  // namespace thps8::restart_request
