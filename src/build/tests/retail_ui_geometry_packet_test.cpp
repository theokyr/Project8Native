#include "retail_ui_geometry_packet.h"

#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::retail_ui;
void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_geometry_packet_test: " << message << '\n';
    std::exit(1);
  }
}
DrawCapture Draw(size_t quads = 1) {
  DrawCapture result;
  result.status = result.scissor_status = Status::Complete;
  result.kind = DrawKind::TextBatch;
  result.captured_vertices = quads * 4;
  result.request.vertex_count = static_cast<uint32_t>(quads * 4);
  for (size_t i = 0; i < result.captured_vertices; ++i)
    result.vertices[i] = {float(i) - 8, 20 - float(i), 0, 1};
  return result;
}
std::array<PrimitiveMatch, 64> Owners(uint32_t id = 1) {
  std::array<PrimitiveMatch, 64> result{};
  for (auto& owner : result)
    owner = {Status::Complete, {0x1000, id + 0x2000, id, 77,
                               PrimitiveRole::TextPrimary, 0}};
  return result;
}
void UnionAndIndependentScissor() {
  GeometryPacket packet;
  auto draw = Draw(2);
  auto owners = Owners();
  owners[1].member.role = PrimitiveRole::TextShadow;
  draw.scissor_enabled = 1;
  draw.requested_scissor = {100, 100, 1, 1};
  packet.Add(draw, owners);
  Check(packet.status == Status::Complete && packet.count == 2 &&
        packet.quads == 2 && packet.matched == 2 && packet.unmatched == 0,
        "primary and shadow have separate complete numeric envelopes");
  Check(packet.entries[0].min_x == -8 && packet.entries[0].max_x == -5 &&
        packet.entries[0].min_y == 17 && packet.entries[0].max_y == 20,
        "all four XY corners union without clipping to requested scissor");
  draw.scissor_status = Status::Unreadable;
  draw.vertices[0].x = -100;
  packet.Add(draw, owners);
  Check(packet.count == 2 && packet.entries[0].quads == 2 &&
        packet.entries[0].min_x == -100 && packet.scissor_incomplete == 1 &&
        packet.status == Status::Complete,
        "scissor read failure stays independent from CPU geometry");
  auto sprite = Draw();
  sprite.kind = DrawKind::Sprite;
  owners[0].member.role = PrimitiveRole::Sprite;
  packet.Add(sprite, owners);
  Check(packet.count == 3, "sprite role is distinct even for same element ID");
  auto auxiliary = Draw();
  auxiliary.kind = DrawKind::AuxiliaryQuad;
  packet.Add(auxiliary, owners);
  Check(packet.status == Status::Complete && packet.ownership_status == Status::Partial &&
        packet.unmatched == 1 && packet.count == 3,
        "auxiliary quad remains unattributed even with a supplied owner");
  auxiliary.kind = DrawKind::TexturedRect;
  packet.Add(auxiliary, owners);
  Check(packet.status == Status::Complete && packet.unmatched == 2 && packet.count == 3,
        "textured callback rectangle never borrows supplied sprite ownership");
}
void UnknownAndIdentity() {
  GeometryPacket packet;
  auto owners = Owners();
  owners[0].status = Status::Missing;
  owners[1].status = Status::Unavailable;
  packet.Add(Draw(3), owners);
  Check(packet.status == Status::Complete && packet.ownership_status == Status::Partial &&
        packet.unmatched == 2 && packet.matched == 1 && packet.count == 1,
        "unknown ownership retained explicitly, not complete attribution");
  for (int conflict = 0; conflict < 3; ++conflict) {
    GeometryPacket bad;
    auto a = Owners();
    bad.Add(Draw(), a);
    if (conflict == 0) ++a[0].member.parent;
    if (conflict == 1) ++a[0].member.element;
    if (conflict == 2) ++a[0].member.id;
    a[0].member.role = PrimitiveRole::TextShadow;
    bad.Add(Draw(), a);
    Check(bad.status == Status::Malformed && bad.count == 0 &&
          bad.entries[0].element == 0, "identity conflict across roles erases envelopes");
    bad.Add(Draw(), Owners());
    Check(bad.status == Status::Malformed && bad.count == 0, "failure is sticky");
  }
}
void InvalidInputs() {
  for (int field = 0; field < 4; ++field) {
    GeometryPacket packet;
    auto draw = Draw(2);
    const float invalid = field % 2 ? std::numeric_limits<float>::infinity()
                                  : std::numeric_limits<float>::quiet_NaN();
    auto& v = draw.vertices[7];
    if (field == 0) v.x = invalid;
    if (field == 1) v.y = invalid;
    if (field == 2) v.z = invalid;
    if (field == 3) v.w = invalid;
    packet.Add(draw, Owners());
    Check(packet.status == Status::NonFinite && packet.count == 0 && packet.quads == 0,
          "late nonfinite coordinate rejects entire draw transactionally");
  }
  for (int malformed = 0; malformed < 7; ++malformed) {
    GeometryPacket packet;
    auto draw = Draw();
    auto owners = Owners();
    if (malformed == 0) draw.captured_vertices = 0;
    if (malformed == 1) draw.captured_vertices = 257;
    if (malformed == 2) draw.captured_vertices = 3;
    if (malformed == 3) draw.request.vertex_count = 8;
    if (malformed == 4) draw.kind = DrawKind::Unknown;
    if (malformed == 5) owners[0].member.element = 0;
    if (malformed == 6) owners[0].member.role = PrimitiveRole::Sprite;
    packet.Add(draw, owners);
    Check(packet.status == Status::Malformed && packet.count == 0,
          "malformed dimensions or complete ownership are rejected");
  }
  GeometryPacket truncated;
  auto draw = Draw();
  draw.status = Status::Truncated;
  truncated.Add(draw, Owners());
  Check(truncated.status == Status::Truncated && truncated.count == 0,
        "truncated captures are not admitted as complete geometry");
  GeometryPacket explicit_failure;
  explicit_failure.Add(Draw(), Owners());
  explicit_failure.Invalidate(Status::Complete);
  Check(explicit_failure.status == Status::Malformed && explicit_failure.count == 0,
        "explicit invalidation never permits Complete failure reason");
}
void CapacityAndFiniteExtremes() {
  GeometryPacket packet;
  auto draw = Draw(64);
  draw.vertices[0].x = -std::numeric_limits<float>::max();
  draw.vertices[1].x = std::numeric_limits<float>::max();
  for (size_t i = 0; i < GeometryPacket::kMaxDraws; ++i) packet.Add(draw, Owners());
  Check(packet.status == Status::Complete && packet.draws == 256 &&
        packet.quads == 16384 && packet.matched == 16384 &&
        packet.entries[0].quads == 16384 &&
        packet.entries[0].min_x == -std::numeric_limits<float>::max() &&
        packet.entries[0].max_x == std::numeric_limits<float>::max(),
        "full bounded capacity and finite extremes need no overflowing subtraction");
  packet.Add(draw, Owners());
  Check(packet.status == Status::Overflow && packet.draws == 256 && packet.count == 0,
        "draw overflow invalidates bounded packet without counter wrap");
  GeometryPacket members;
  for (uint32_t i = 1; i <= GeometryPacket::kMaxEntries; ++i)
    members.Add(Draw(), Owners(i));
  Check(members.status == Status::Complete && members.count == 128,
        "all element-role slots are usable");
  members.Add(Draw(), Owners(1));
  Check(members.status == Status::Complete && members.count == 128,
        "existing element union does not consume capacity");
  members.Add(Draw(), Owners(129));
  Check(members.status == Status::Overflow && members.count == 0,
        "element-role overflow erases all envelopes");
}

uint32_t Packed(int32_t x, int32_t y) {
  return (static_cast<uint32_t>(x) & 0x7fff) |
         ((static_cast<uint32_t>(y) & 0x7fff) << 16);
}
DrawCapture BoxDraw(size_t quads = 1, float left = -10, float top = -10,
                    float right = 10, float bottom = 10) {
  auto draw = Draw(quads);
  draw.packed_scissor_tl = Packed(-5, -5);
  draw.packed_scissor_br = Packed(5, 5);
  for (size_t i = 0; i < quads; ++i) {
    draw.vertices[4 * i] = {left, top, 0, 1};
    draw.vertices[4 * i + 1] = {right, top, 0, 1};
    draw.vertices[4 * i + 2] = {right, bottom, 0, 1};
    draw.vertices[4 * i + 3] = {left, bottom, 0, 1};
  }
  return draw;
}
void ClippedShapesAreIndependent() {
  GeometryPacket packet;
  auto draw = BoxDraw();
  draw.scissor_enabled = 0;
  draw.requested_scissor = {100, 100, -1, -1};
  packet.Add(draw, Owners());
  Check(packet.status == Status::Complete && packet.clip_status == Status::Complete &&
        packet.shape_count == 1 && packet.nonempty_shapes == 1 && packet.count == 1,
        "matched convex quad has independently valid clipped shape");
  const auto& shape = packet.shapes[0];
  Check(shape.envelope == 0 && shape.polygon.count == 4 &&
        shape.polygon.Contains({-5, -5}) && !shape.polygon.Contains({5, 0}) &&
        !shape.polygon.Contains({-6, 0}), "signed cached box clips source coordinates");
  Check(packet.entries[0].min_x == -10 && packet.entries[0].max_x == 10,
        "clip does not replace unmodified raw envelope");
  auto second = BoxDraw(1, 0, 0, 4, 4);
  second.packed_scissor_tl = Packed(1, 1);
  second.packed_scissor_br = Packed(3, 3);
  packet.Add(second, Owners());
  Check(packet.count == 1 && packet.entries[0].quads == 2 && packet.shape_count == 2 &&
        packet.nonempty_shapes == 2 && packet.shapes[1].envelope == 0,
        "same owner retains distinct per-quad shapes rather than clipped AABB union");
  Check(packet.shapes[0].polygon.Contains({-4, -4}) &&
        !packet.shapes[1].polygon.Contains({-4, -4}) &&
        packet.shapes[1].polygon.Contains({2, 2}), "per-draw positive and negative cached boxes preserved");
  auto empty = BoxDraw(1, 20, 20, 30, 30);
  packet.Add(empty, Owners());
  Check(packet.shape_count == 3 && packet.nonempty_shapes == 2 &&
        packet.shapes[2].polygon.count == 0 && packet.entries[0].max_x == 30,
        "empty clipped shape remains accounted without erasing raw geometry");
  auto unknown = Owners();
  unknown[0].status = Status::Missing;
  packet.Add(draw, unknown);
  Check(packet.shape_count == 3 && packet.unmatched == 1 && packet.ownership_status == Status::Partial,
        "unattributed quad does not manufacture an owned clipped shape");
}
void ClipFailuresPreserveRaw() {
  for (int failure = 0; failure < 4; ++failure) {
    GeometryPacket packet;
    packet.Add(BoxDraw(), Owners());
    auto draw = BoxDraw();
    Status expected = Status::Malformed;
    if (failure == 0) { draw.scissor_status = Status::Unreadable; expected = Status::Unreadable; }
    if (failure == 1) { draw.packed_scissor_br = Packed(-6, 5); expected = Status::NegativeDimension; }
    if (failure == 2) draw.vertices[2] = {-9, -9, 0, 1}; // Concave outline.
    if (failure == 3) std::swap(draw.vertices[1], draw.vertices[2]); // Bow tie.
    packet.Add(draw, Owners());
    Check(packet.status == Status::Complete && packet.count == 1 && packet.matched == 2 &&
          packet.entries[0].quads == 2 && packet.clip_status == expected &&
          packet.shape_count == 0 && packet.nonempty_shapes == 0 &&
          packet.shapes[0].polygon.count == 0,
          "clip failure clears all shapes while retaining raw attributed geometry");
    packet.Add(BoxDraw(), Owners());
    Check(packet.status == Status::Complete && packet.matched == 3 &&
          packet.clip_status == expected && packet.shape_count == 0,
          "clip failure remains sticky while raw capture continues");
  }
}
void ClipCapacityAndPacketFailure() {
  GeometryPacket packet;
  for (size_t i = 0; i < GeometryPacket::kMaxClippedShapes / 64; ++i)
    packet.Add(BoxDraw(64), Owners());
  Check(packet.status == Status::Complete && packet.clip_status == Status::Complete &&
        packet.shape_count == 512 && packet.nonempty_shapes == 512 &&
        packet.shapes[511].polygon.Contains({0, 0}), "all 512 clipped shape slots usable");
  packet.Add(BoxDraw(), Owners());
  Check(packet.status == Status::Complete && packet.clip_status == Status::Overflow &&
        packet.shape_count == 0 && packet.nonempty_shapes == 0 &&
        packet.shapes[511].polygon.count == 0 && packet.matched == 513 &&
        packet.entries[0].quads == 513, "shape overflow clears clips but accepts raw quad");
  packet.Add(BoxDraw(), Owners());
  Check(packet.matched == 514 && packet.clip_status == Status::Overflow && packet.shape_count == 0,
        "raw packet continues after independent shape capacity exhaustion");
  GeometryPacket invalid;
  invalid.Add(BoxDraw(), Owners());
  auto failed = BoxDraw();
  failed.status = Status::Unreadable;
  invalid.Add(failed, Owners());
  Check(invalid.status == Status::Unreadable && invalid.count == 0 &&
        invalid.clip_status == Status::Unavailable && invalid.shape_count == 0 &&
        invalid.nonempty_shapes == 0 && invalid.shapes[0].polygon.count == 0,
        "whole-packet invalidation erases previously usable clips");
}
}  // namespace

int main() {
  UnionAndIndependentScissor();
  UnknownAndIdentity();
  InvalidInputs();
  CapacityAndFiniteExtremes();
  ClippedShapesAreIndependent();
  ClipFailuresPreserveRaw();
  ClipCapacityAndPacketFailure();
  std::cout << "retail_ui_geometry_packet_test: all checks passed\n";
}
