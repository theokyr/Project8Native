#include "restart_request.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int failures = 0;
#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << '\n'; ++failures; } } while (false)

std::string Read(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}

}  // namespace

int main(int argc, char **argv) {
  CHECK(argc == 2);
  if (argc != 2)
    return 1;
  const auto root = std::filesystem::path(argv[1]) / "restart-request-test";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root);
  const auto ticket = std::filesystem::temp_directory_path() /
      "thps-p8-restart-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  std::filesystem::remove(ticket);
  { std::ofstream create(ticket, std::ios::binary); }
  std::filesystem::permissions(
      ticket, std::filesystem::perms::owner_read |
                  std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace);
  constexpr std::string_view nonce = "0123456789abcdef0123456789abcdef";
  CHECK(thps8::restart_request::Publish(ticket, nonce));
  CHECK(Read(ticket) == "thps-p8-request-v2\n0123456789abcdef0123456789abcdef\nrestart-game\n");
  CHECK(!thps8::restart_request::Publish(ticket, nonce));
  CHECK(thps8::restart_request::Withdraw(ticket, nonce));
  CHECK(!std::filesystem::exists(ticket));

  { std::ofstream create(ticket, std::ios::binary); }
  std::filesystem::permissions(
      ticket, std::filesystem::perms::owner_read |
                  std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace);
  CHECK(thps8::restart_request::Publish(
      ticket, nonce, thps8::restart_request::RequestKind::OpenProfiles));
  CHECK(Read(ticket) == "thps-p8-request-v2\n0123456789abcdef0123456789abcdef\nopen-profiles\n");
  CHECK(thps8::restart_request::Withdraw(ticket, nonce));

  { std::ofstream legacy(ticket, std::ios::binary);
    legacy << "thps-p8-restart-v1\n" << nonce << "\n"; }
  std::filesystem::permissions(
      ticket, std::filesystem::perms::owner_read |
                  std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace);
  CHECK(thps8::restart_request::Withdraw(ticket, nonce));

  { std::ofstream create(ticket, std::ios::binary); }
  std::filesystem::permissions(
      ticket, std::filesystem::perms::owner_read |
                  std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace);
  CHECK(!thps8::restart_request::Publish(
      ticket, nonce, static_cast<thps8::restart_request::RequestKind>(99)));
  CHECK(Read(ticket).empty());
  std::filesystem::remove(ticket);

  const auto foreign = root / "foreign";
  { std::ofstream output(foreign, std::ios::binary); output << "foreign"; }
  CHECK(!thps8::restart_request::Withdraw(foreign, nonce));
  CHECK(Read(foreign) == "foreign");

  const auto arbitrary = root / "thps-p8-restart-bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  { std::ofstream create(arbitrary, std::ios::binary); }
  CHECK(!thps8::restart_request::Publish(arbitrary, nonce));

  const auto weak_mode = std::filesystem::temp_directory_path() /
      "thps-p8-restart-cccccccccccccccccccccccccccccccc";
  { std::ofstream create(weak_mode, std::ios::binary); }
  std::filesystem::permissions(weak_mode, std::filesystem::perms::owner_read |
      std::filesystem::perms::owner_write |
      std::filesystem::perms::group_read,
      std::filesystem::perm_options::replace);
  CHECK(!thps8::restart_request::Publish(weak_mode, nonce));
  CHECK(!thps8::restart_request::Withdraw(weak_mode, nonce));
  std::filesystem::remove(weak_mode);

  const auto blocked = std::filesystem::temp_directory_path() /
      "thps-p8-restart-dddddddddddddddddddddddddddddddd";
  { std::ofstream create(blocked, std::ios::binary); }
  std::filesystem::permissions(blocked, std::filesystem::perms::owner_read |
      std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace);
  auto blocked_temp = blocked;
  blocked_temp += ".write-";
  blocked_temp += nonce;
  { std::ofstream create(blocked_temp, std::ios::binary); }
  CHECK(!thps8::restart_request::Publish(blocked, nonce));
  std::filesystem::remove(blocked);
  std::filesystem::remove(blocked_temp);

  thps8::restart_request::PendingTicket pending;
  CHECK(pending.Arm({root / "queued", std::string(nonce)}));
  const auto canceled = pending.Take();
  CHECK(canceled && canceled->nonce == nonce);
  CHECK(!pending.Take());
  CHECK(pending.Arm({root / "executing", std::string(nonce)}));
  const auto executing = pending.Take();
  CHECK(executing && executing->path.filename() == "executing");
  CHECK(!pending.Take());

  const auto invalid = root / "invalid";
  { std::ofstream create(invalid, std::ios::binary); }
  CHECK(!thps8::restart_request::Publish(invalid, "not-a-valid-nonce"));
  CHECK(Read(invalid).empty());

  const auto target = root / "target";
  { std::ofstream create(target, std::ios::binary); }
  const auto link = std::filesystem::temp_directory_path() /
      "thps-p8-restart-eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
  std::filesystem::remove(link);
  std::filesystem::create_symlink(target, link);
  CHECK(!thps8::restart_request::Publish(link, nonce));
  CHECK(!thps8::restart_request::Withdraw(link, nonce));
  CHECK(Read(target).empty());
  std::filesystem::remove_all(root);
  return failures == 0 ? 0 : 1;
}
