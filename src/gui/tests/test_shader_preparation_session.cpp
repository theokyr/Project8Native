#include "../src/shader_preparation_session.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

static_assert(!std::is_copy_constructible_v<thps::ShaderPreparationSession>);
static_assert(!std::is_copy_assignable_v<thps::ShaderPreparationSession>);
static_assert(!std::is_move_constructible_v<thps::ShaderPreparationSession>);
static_assert(!std::is_move_assignable_v<thps::ShaderPreparationSession>);

namespace {
int failures = 0;
void Check(bool condition, const char* message) {
  if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}
const std::string hash(64, 'a'), request(64, 'b');
thps::ShaderPreparationAuthority Authority() { return {"/approved/recipe.json", hash, "/scratch/new-work"}; }
std::vector<std::string> Args() {
  return {"/bundle/thps_p8_launch", "--launcher-shader-store=/data/store",
          "--launcher-shader-request=" + request, "--", "--gpu_plugin=xenos",
          "--vulkan_constants_dynamic_offsets=true", "space argument"};
}
thps::ShaderPreparationSession Session() { return {Authority(), "/data/store", request}; }
}

int main() {
  using State = thps::ShaderPreparationState;
  const auto args = Args();
  auto session = Session();
  Check(session.state() == State::kReady, "valid supplied authority is not approval");
  Check(session.TakeLaunchArgv(args).empty() && !session.Confirm(args), "CLI/direct Play cannot approve");
  Check(session.BeginReview(args), "review captures exact launch arguments");
  Check(session.TakeLaunchArgv(args).empty(), "review alone cannot launch and clears review");
  Check(!session.Confirm(args), "failed handoff remains unapproved");
  Check(session.BeginReview(args) && session.Confirm(args), "explicit confirmation approves exact review");
  const auto launch = session.TakeLaunchArgv(args);
  auto expected = args;
  expected.insert(std::find(expected.begin(), expected.end(), "--"), {
      "--launcher-shader-prepare-recipe=/approved/recipe.json",
      "--launcher-shader-prepare-sha256=" + hash,
      "--launcher-shader-prepare-work=/scratch/new-work", "--launcher-shader-prepare-trust"});
  Check(launch == expected, "only four supervisor flags inserted before boundary, settings unchanged");
  Check(session.state() == State::kDispatched && session.TakeLaunchArgv(args).empty() &&
        !session.BeginReview(args) && !session.Confirm(args), "one NEW work directory cannot be reused");
  session.Cancel();
  Check(session.state() == State::kDispatched, "cancel cannot rearm dispatched authority");
  for (bool after_confirmation : {false, true}) {
    auto current = Session();
    Check(current.BeginReview(args), "fresh review");
    if (after_confirmation) Check(current.Confirm(args), "fresh confirmation");
    auto changed = args; changed[5] = "--vulkan_constants_dynamic_offsets=false";
    Check(after_confirmation ? current.TakeLaunchArgv(changed).empty() : !current.Confirm(changed),
          "managed settings mutation invalidates approval");
    Check(current.state() == State::kReady && current.TakeLaunchArgv(args).empty(),
          "returning to old settings does not restore consent");
  }
  auto cancelled = Session(); cancelled.BeginReview(args); cancelled.Confirm(args); cancelled.Cancel();
  Check(cancelled.state() == State::kReady && cancelled.TakeLaunchArgv(args).empty(), "cancel drops approval");
  for (const std::string& bad : std::vector<std::string>{"--launcher-shader-prepare-trust", "--prepare-shader-trust",
       "--launcher-profile=Deck", "--launcher-profiles-root=/profiles", "--launcher-capture-unknown",
       "--gpu_shader_pack_strict=true", "--no-async_shader_compilation", "--check", "--json",
       "--launcher-shader-request=" + request, "--", std::string("bad\0value", 9)}) {
    auto invalid = args; invalid.push_back(bad); auto current = Session();
    Check(!current.BeginReview(invalid), "conflicting/smuggled authority never enters review");
  }
  for (std::size_t index : {1u, 2u}) {
    auto invalid = args; invalid.erase(invalid.begin() + index); auto current = Session();
    Check(!current.BeginReview(invalid), "paired selection is mandatory");
  }
  auto no_separator = args; no_separator.erase(no_separator.begin() + 3);
  auto boundary_optional = Session();
  Check(boundary_optional.BeginReview(no_separator) && boundary_optional.Confirm(no_separator),
        "existing GUI without extra child args does not require an invented separator");
  const auto without_separator = boundary_optional.TakeLaunchArgv(no_separator);
  Check(without_separator.size() == no_separator.size() + 4 &&
        std::equal(no_separator.begin(), no_separator.end(), without_separator.begin()),
        "without separator flags append while preserving all existing arguments");
  for (auto authority : std::vector<thps::ShaderPreparationAuthority>{
       {"relative", hash, "/scratch/work"}, {"/approved/recipe", "ABC", "/scratch/work"},
       {"/approved/recipe", hash, "/data/store/work"}, {"/data/store/recipe", hash, "/scratch/work"},
       {"/approved//recipe", hash, "/scratch/work"}, {"/approved/recipe", hash, "/"}}) {
    thps::ShaderPreparationSession invalid(authority, "/data/store", request);
    Check(invalid.state() == State::kInvalid && !invalid.BeginReview(args), "invalid authority blocks review");
  }
  thps::ShaderPreparationSession disabled;
  Check(disabled.state() == State::kDisabled && !disabled.BeginReview(args), "unconfigured path never grants authority");
  Check(thps::ShaderPreparationSession::TrustNotice().find("not yet validated") != std::string_view::npos,
        "notice does not impersonate native validation");
  return failures ? 1 : 0;
}
