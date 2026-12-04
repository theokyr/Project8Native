#include "retail_ui_draw_capture.h"

#include <bit>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace thps8::retail_ui;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_draw_capture_test: " << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  std::map<uint32_t, uint8_t> bytes;
  std::vector<std::pair<uint32_t, size_t>> reads;
  uint32_t throw_address = 0;
  DrawRequest request{0x8234fd14, 0x10000, 13, 4, 0x827ddb80, 28};

  void Word(uint32_t address, uint32_t value) {
    for (uint32_t i = 0; i < 4; ++i)
      bytes[address + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
  }
  void Float(uint32_t address, float value) { Word(address, std::bit_cast<uint32_t>(value)); }
  void Vertices(uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t address = request.vertices + i * request.stride;
      // Deliberately non-axis-aligned, alternating order and signed coordinates.
      Float(address, i % 2 == 0 ? -static_cast<float>(i) - 0.25f : static_cast<float>(i) + 0.5f);
      Float(address + 4, 17.75f - static_cast<float>(i));
      Float(address + 8, -0.125f);
      Float(address + 12, 2.5f);
      // Color and UV bytes intentionally do not exist in this reader.
    }
  }
  void Scissor() {
    Word(request.device + 11584, 0x10203040);
    Word(request.device + 12400, std::bit_cast<uint32_t>(int32_t{-37}));
    Word(request.device + 12404, 51);
    Word(request.device + 12408, 777);
    Word(request.device + 12412, std::bit_cast<uint32_t>(int32_t{-9}));
    Word(request.device + 10308, 0x12345678);
    Word(request.device + 10312, 0x90abcdef);
  }
  static bool Read(void* context, uint32_t address, void* data, size_t count) {
    auto& f = *static_cast<Fixture*>(context);
    f.reads.emplace_back(address, count);
    if (address == f.throw_address) throw std::runtime_error("synthetic read exception");
    auto* output = static_cast<uint8_t*>(data);
    for (size_t i = 0; i < count; ++i) {
      auto found = f.bytes.find(address + static_cast<uint32_t>(i));
      if (found == f.bytes.end()) return false;
      output[i] = found->second;
    }
    return true;
  }
  DrawCapture Run() { return CaptureDraw(Read, this, request); }
};

void CheckRequest(const DrawRequest& actual, const DrawRequest& expected) {
  Check(actual.caller_lr == expected.caller_lr && actual.device == expected.device &&
        actual.topology == expected.topology && actual.vertex_count == expected.vertex_count &&
        actual.vertices == expected.vertices && actual.stride == expected.stride,
        "request metadata retained exactly");
}

void TestAdmission() {
  Fixture f;
  const auto valid = f.request;
  for (uint32_t lr : {0u, 0x8234fd10u, 0x8234fd18u, 0x82372fe0u, 0x82372fe8u}) {
    f.request.caller_lr = lr;
    const auto capture = f.Run();
    Check(capture.kind == DrawKind::Unknown && capture.status == Status::Unavailable,
          "only exact caller return addresses identify a draw kind");
    Check(f.reads.empty(), "unknown caller never reads guest memory");
    CheckRequest(capture.request, f.request);
  }
  for (int field = 0; field < 6; ++field) {
    f.request = valid;
    if (field == 0) f.request.device = 0;
    if (field == 1) f.request.topology = 12;
    if (field == 2) f.request.vertex_count = 0;
    if (field == 3) f.request.vertex_count = 6;
    if (field == 4) f.request.vertices += 4;
    if (field == 5) f.request.stride = 36;
    const auto capture = f.Run();
    Check(capture.kind == DrawKind::TextBatch && capture.status == Status::Malformed,
          "text ABI and fixed-buffer mismatches rejected");
    Check(f.reads.empty(), "malformed text admission performs no reads");
  }
  f.request = valid;
  for (uint32_t count : {1028u, 0xfffffffcu}) {
    f.request.vertex_count = count;
    Check(f.Run().status == Status::Malformed, "text count above retail batch capacity rejected");
    Check(f.reads.empty(), "oversized batch rejected before memory reads");
  }
  f.request = valid;
  const auto absent = CaptureDraw(nullptr, nullptr, f.request);
  Check(absent.kind == DrawKind::TextBatch && absent.status == Status::Unavailable &&
        absent.scissor_status == Status::Unavailable && absent.captured_vertices == 0,
        "null reader remains unavailable without exceptions");
}

void TestValuesAndReadBoundary() {
  Fixture f;
  f.Vertices(4); f.Scissor();
  const auto before = f.bytes;
  const auto capture = f.Run();
  Check(capture.status == Status::Complete && capture.scissor_status == Status::Complete &&
        capture.captured_vertices == 4, "complete text quad and independent scissor capture");
  CheckRequest(capture.request, f.request);
  Check(capture.vertices[0].x == -0.25f && capture.vertices[1].x == 1.5f &&
        capture.vertices[2].x == -2.25f && capture.vertices[3].x == 3.5f &&
        capture.vertices[0].y == 17.75f && capture.vertices[3].y == 14.75f &&
        capture.vertices[2].z == -0.125f && capture.vertices[2].w == 2.5f,
        "BE coordinate values preserve original order, signs and non-AABB shape");
  Check(capture.scissor_enabled == 0x10203040 &&
        capture.requested_scissor == std::array<int32_t, 4>{-37, 51, 777, -9} &&
        capture.packed_scissor_tl == 0x12345678 && capture.packed_scissor_br == 0x90abcdef,
        "scissor is raw independent signed and packed device state, not normalized bounds");
  Check(f.reads.size() == 11, "four coordinate reads and seven state reads only");
  for (size_t i = 0; i < 4; ++i)
    Check(f.reads[i] == std::pair<uint32_t, size_t>{f.request.vertices + static_cast<uint32_t>(i) * 28, 16},
          "each vertex reads precisely XYZW, never color or UV");
  Check(f.bytes == before, "capture does not mutate guest data");
}

void TestSpriteAndLimits() {
  for (uint32_t stride : {28u, 36u}) {
    Fixture f;
    f.request = {0x82372fe4, 0x10000, 13, 4, 0x82803ac8, stride};
    f.Vertices(4); f.Scissor();
    auto capture = f.Run();
    Check(capture.kind == DrawKind::Sprite && capture.status == Status::Complete &&
          capture.vertices[3].x == 3.5f, "both sprite layouts retain coordinate order");
    for (size_t i = 0; i < 4; ++i)
      Check(f.reads[i] == std::pair<uint32_t, size_t>{f.request.vertices + static_cast<uint32_t>(i) * stride, 16},
            "sprite layout skips every non-coordinate field");
    const auto valid = f.request;
    for (int invalid = 0; invalid < 3; ++invalid) {
      f.request = valid; f.reads.clear();
      if (invalid == 0) f.request.vertex_count = 8;
      if (invalid == 1) f.request.stride = 32;
      if (invalid == 2) f.request.vertices += 4;
      Check(f.Run().status == Status::Malformed && f.reads.empty(),
            "sprite count, stride and fixed buffer gated before reads");
    }
  }
  for (uint32_t count : {4u, 256u, 260u, 1024u}) {
    Fixture f;
    f.request.vertex_count = count;
    const uint32_t admitted = count > 256 ? 256 : count;
    f.Vertices(admitted); f.Scissor();
    const auto capture = f.Run();
    Check(capture.captured_vertices == admitted &&
          capture.status == (count > 256 ? Status::Truncated : Status::Complete) &&
          capture.scissor_status == Status::Complete && f.reads.size() == admitted + 7,
          "sample limit is explicit and never reads beyond 256 vertices");
  }
}

void TestFailures() {
  Fixture missing;
  missing.Vertices(4);
  auto capture = missing.Run();
  Check(capture.status == Status::Complete && capture.captured_vertices == 4 &&
        capture.scissor_status == Status::Unreadable, "missing device state does not invalidate geometry");
  missing.throw_address = missing.request.device + 11584;
  capture = missing.Run();
  Check(capture.status == Status::Complete && capture.scissor_status == Status::CallbackException,
        "scissor callback exception is contained and separate");
  missing.request.device = 0xfffffff0;
  missing.reads.clear();
  capture = missing.Run();
  Check(capture.status == Status::Complete && capture.scissor_status == Status::Overflow &&
        missing.reads.size() == 4, "overflow device address never reaches reader");

  Fixture partial_scissor;
  partial_scissor.Vertices(4); partial_scissor.Scissor();
  partial_scissor.bytes.erase(partial_scissor.request.device + 12408);
  capture = partial_scissor.Run();
  Check(capture.status == Status::Complete && capture.scissor_status == Status::Unreadable &&
        capture.requested_scissor[0] == -37 && capture.requested_scissor[1] == 51 &&
        capture.packed_scissor_tl == 0, "failed scissor preserves readable prefix without claiming completion");

  Fixture unreadable;
  unreadable.Vertices(1); unreadable.Scissor();
  capture = unreadable.Run();
  Check(capture.status == Status::Unreadable && capture.captured_vertices == 1 &&
        capture.scissor_status == Status::Unavailable, "vertex read failure preserves only valid prefix");
  unreadable.throw_address = unreadable.request.vertices;
  capture = unreadable.Run();
  Check(capture.status == Status::CallbackException && capture.captured_vertices == 0,
        "coordinate callback exception cannot escape noexcept capture");

  for (uint32_t offset : {0u, 4u, 8u, 12u}) {
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()}) {
      Fixture nonfinite;
      nonfinite.Vertices(4); nonfinite.Scissor();
      nonfinite.Float(nonfinite.request.vertices + nonfinite.request.stride + offset, invalid);
      capture = nonfinite.Run();
      Check(capture.status == Status::NonFinite && capture.captured_vertices == 1 &&
            capture.scissor_status == Status::Unavailable && nonfinite.reads.size() == 2,
            "every nonfinite XYZW component rejected before retaining vertex or reading state");
    }
  }
}
}  // namespace

int main() {
  {
    Fixture rect;
    rect.request = {0x8222bf94, 0x10000, 6, 4, 0x20060, 20, 0x20000};
    for (uint32_t i = 0; i < 4; ++i) {
      rect.Float(rect.request.vertices + i * 20, float(i));
      rect.Float(rect.request.vertices + i * 20 + 4, -float(i));
      rect.Float(rect.request.vertices + i * 20 + 8, 0);
      // UV deliberately absent; the fourth word must not be read as W.
    }
    rect.Scissor();
    const auto capture = rect.Run();
    Check(capture.status == Status::Complete && capture.kind == DrawKind::TexturedRect &&
          capture.vertices[3].x == 3 && capture.vertices[3].w == 1,
          "stack-backed XYZUV rectangle reads only XYZ and marks synthetic W");
    for (int field = 0; field < 5; ++field) {
      auto bad = rect; bad.reads.clear();
      if (field == 0) ++bad.request.vertices;
      if (field == 1) bad.request.entry_stack = 0xfffffff0;
      if (field == 2) bad.request.topology = 13;
      if (field == 3) bad.request.stride = 28;
      if (field == 4) bad.request.vertex_count = 8;
      Check(bad.Run().status == Status::Malformed && bad.reads.empty(),
            "textured rectangle requires exact caller stack and layout");
    }
  }
  {
    Fixture auxiliary;
    auxiliary.request = {0x82371868, 0x10000, 13, 4, 0x82803a30, 28};
    auxiliary.Vertices(4); auxiliary.Scissor();
    Check(auxiliary.Run().status == Status::Complete &&
          auxiliary.Run().kind == DrawKind::AuxiliaryQuad,
          "distinct auxiliary submit captured at exact ABI");
    for (int field = 0; field < 3; ++field) {
      auto malformed = auxiliary;
      malformed.reads.clear();
      if (field == 0) malformed.request.vertices = 0x82803ac8;
      if (field == 1) malformed.request.stride = 36;
      if (field == 2) malformed.request.vertex_count = 8;
      Check(malformed.Run().status == Status::Malformed && malformed.reads.empty(),
            "auxiliary wrong source, stride or count rejected before reads");
    }
  }
  TestAdmission(); TestValuesAndReadBoundary(); TestSpriteAndLimits(); TestFailures();
  std::cout << "retail_ui_draw_capture_test: passed\n";
}
