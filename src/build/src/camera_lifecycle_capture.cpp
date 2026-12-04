#include "camera_lifecycle_capture.h"

#include <array>
#include <limits>

namespace thps8::camera_lifecycle {
namespace {

camera_continuity::CheckedSlot ReadSlot(const CaptureOps &ops,
                                        std::uint32_t owner) noexcept {
  camera_continuity::CheckedSlot result{};
  if (owner == 0 || ops.read == nullptr ||
      owner > std::numeric_limits<std::uint32_t>::max() - kCameraSlotOffset)
    return result;
  std::uint8_t bytes[4]{};
  if (!ops.read(ops.read_context, owner + kCameraSlotOffset, bytes,
                sizeof(bytes)))
    return result;
  result.valid = true;
  result.value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
                 (static_cast<std::uint32_t>(bytes[1]) << 16) |
                 (static_cast<std::uint32_t>(bytes[2]) << 8) |
                 static_cast<std::uint32_t>(bytes[3]);
  return result;
}

struct PublishContext {
  const CaptureOps *ops = nullptr;
  OuterKind kind = OuterKind::Create;
  camera_continuity::CheckedSlot pre{};
  camera_continuity::CheckedSlot post{};
  std::uint32_t requested = 0;
  camera_continuity::BoundaryOwner producer = 0;
};

thread_local std::array<PublishContext *, 8> capture_scopes{};
thread_local std::size_t capture_depth = 0;

struct CaptureScope {
  explicit CaptureScope(PublishContext *context) noexcept : pushed(false) {
    if (capture_depth < capture_scopes.size()) {
      capture_scopes[capture_depth++] = context;
      pushed = true;
    }
  }
  ~CaptureScope() {
    if (pushed && capture_depth != 0)
      capture_scopes[--capture_depth] = nullptr;
  }
  bool pushed;
};

void Publish(void *opaque, Observation observation,
             std::uint32_t private_owner) {
  auto &context = *static_cast<PublishContext *>(opaque);
  if (observation.status == CompositionStatus::OrphanClear ||
      observation.status == CompositionStatus::ScopeOverflow) {
    observation.pre_read_valid = context.pre.valid;
    observation.post_read_valid = context.post.valid;
    observation.post_zero = context.post.valid && context.post.value == 0;
    observation.postcondition_match = observation.post_zero;
  }
  if (context.ops->sink != nullptr)
    context.ops->sink(context.ops->sink_context, observation, private_owner,
                      context.pre, context.post, context.requested,
                      context.producer);
}

Composer MakeComposer(PublishContext &context) noexcept {
  return {.publish_context = &context, .publish = &Publish};
}

} // namespace

void CaptureCreate(const CaptureOps &ops, void *guest_context,
                   std::uint8_t *base, CallerRole caller,
                   camera_continuity::BoundaryOwner producer) noexcept {
  PublishContext context{
      .ops = &ops, .kind = OuterKind::Create, .producer = producer};
  ops.original(ops.original_context, guest_context, base);
  const std::uint32_t owner =
      ops.result_register != nullptr ? ops.result_register(guest_context) : 0;
  CaptureScope capture_scope(&context);
  const auto scope = BeginScope(OuterKind::Create, caller, owner);
  const auto post = ReadSlot(ops, owner);
  context.post = post;
  FinishScope(scope, MakeComposer(context), false, post.valid,
              post.valid && post.value == 0,
              owner != 0 && post.valid && post.value == 0);
}

void CaptureAssignment(const CaptureOps &ops, void *guest_context,
                       std::uint8_t *base, std::uint32_t owner,
                       std::uint32_t requested, CallerRole caller,
                       camera_continuity::BoundaryOwner producer) noexcept {
  const auto pre = ReadSlot(ops, owner);
  PublishContext context{.ops = &ops,
                         .kind = OuterKind::Assignment,
                         .pre = pre,
                         .requested = requested,
                         .producer = producer};
  CaptureScope capture_scope(&context);
  const auto scope = BeginScope(OuterKind::Assignment, caller, owner);
  ops.original(ops.original_context, guest_context, base);
  const auto post = ReadSlot(ops, owner);
  context.post = post;
  FinishScope(scope, MakeComposer(context), pre.valid, post.valid,
              post.valid && post.value == 0,
              post.valid && post.value == requested);
}

void CaptureLogicalRetire(const CaptureOps &ops, void *guest_context,
                          std::uint8_t *base, CallerRole caller,
                          camera_continuity::BoundaryOwner producer) noexcept {
  PublishContext context{
      .ops = &ops, .kind = OuterKind::LogicalRetire, .producer = producer};
  CaptureScope capture_scope(&context);
  const auto scope = BeginScope(OuterKind::LogicalRetire, caller, 0);
  ops.original(ops.original_context, guest_context, base);
  // The exact nested clear supplies the private owner. The composer publishes
  // it only now, after the outer logical-retire call has completed.
  FinishScope(scope, MakeComposer(context), context.pre.valid,
              context.post.valid, context.post.valid && context.post.value == 0,
              context.post.valid && context.post.value == 0);
}

void CaptureClearHelper(const CaptureOps &ops, void *guest_context,
                        std::uint8_t *base, std::uint32_t owner,
                        std::uint32_t lr,
                        camera_continuity::BoundaryOwner producer) noexcept {
  const auto pre = ReadSlot(ops, owner);
  ops.original(ops.original_context, guest_context, base);
  const auto post = ReadSlot(ops, owner);
  PublishContext context{
      .ops = &ops, .pre = pre, .post = post, .producer = producer};
  const auto composer = MakeComposer(context);
  const auto result = NoteNestedClear(owner, lr, &composer);
  if (!result.orphan && capture_depth != 0) {
    auto *outer = capture_scopes[capture_depth - 1];
    if (outer != nullptr && outer->kind == OuterKind::LogicalRetire &&
        lr == 0x823223F0u) {
      outer->pre = pre;
      outer->post = post;
    }
  }
}

} // namespace thps8::camera_lifecycle
