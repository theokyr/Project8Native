#include "retail_ui_probe.h"

#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

namespace {
using namespace thps8::retail_ui;

void Check(bool condition, const char* what) {
  if (!condition) {
    std::cerr << "retail_ui_probe_test: " << what << '\n';
    std::exit(1);
  }
}

struct Fixture {
  std::map<uint32_t, uint8_t> bytes;
  size_t scalar_reads = 0, reads = 0;
  std::map<uint32_t, size_t> reads_by_address;
  bool throws = false;
  static constexpr uint32_t target = 7;
  Fixture() {
    U32(0x82750290, 0x1000);
    U32(0x82000bf4, std::bit_cast<uint32_t>(0.1f));
    F32(0x82803a04, -3.5f); F32(0x82803a08, 8.25f); F32(0x826e63a4, 1.75f);
    U32(0x827f1e38, 1200); U32(0x827f1e3c, 700);
    U32(0x827f9448, 1198); U32(0x827f944c, 698);
    Fill(0x1000, 16); U32(0x1008, 0x1100); U32(0x100c, 0x1200);
    Fill(0x1100, 24); Fill(0x1200, 24);
    U32(0x1100, 2); U32(0x1104, 0x2000);
    U32(0x1200, 2); U32(0x1204, 0x3000);
    Fill(0x2000, 48); Fill(0x3000, 48);
    Node(0x2024, target, 0x4000, 0);
    ElementAt(0x4000, target);
    U32(0x829708e4, 0x8000); Fill(0x8000, 1260);
  }
  void Fill(uint32_t address, size_t count) {
    for (size_t i = 0; i < count; ++i) bytes[address + static_cast<uint32_t>(i)] = 0;
  }
  void U32(uint32_t address, uint32_t value) {
    for (uint32_t i = 0; i < 4; ++i) bytes[address + i] = uint8_t(value >> (24 - i * 8));
  }
  void F32(uint32_t address, float value) { U32(address, std::bit_cast<uint32_t>(value)); }
  void S16(uint32_t address, int16_t value) {
    const auto bits = std::bit_cast<uint16_t>(value);
    bytes[address] = uint8_t(bits >> 8); bytes[address + 1] = uint8_t(bits);
  }
  void Node(uint32_t address, uint32_t id, uint32_t value, uint32_t next) {
    U32(address, id); U32(address + 4, value); U32(address + 8, next);
  }
  void ElementAt(uint32_t address, uint32_t id) {
    Fill(address, 416); U32(address + 40, id);
    F32(address + 196, 2); F32(address + 200, 3);
    F32(address + 380, 4); F32(address + 384, 5);
    F32(address + 372, 6); F32(address + 376, 7);
    F32(address + 408, 10); F32(address + 412, 20);
  }
  void FocusAt(uint32_t address, uint32_t id, uint32_t next, uint8_t exclusion) {
    Fill(address, 22); U32(address + 12, id); U32(address + 16, next);
    bytes[address + 21] = exclusion;
  }
  static bool Read(void* raw, uint32_t address, void* data, size_t count) {
    auto& f = *static_cast<Fixture*>(raw);
    ++f.reads;
    ++f.reads_by_address[address];
    if (address == 0x82000bf4) ++f.scalar_reads;
    if (f.throws) throw std::runtime_error("synthetic reader failure");
    auto* out = static_cast<uint8_t*>(data);
    for (size_t i = 0; i < count; ++i) {
      const auto found = f.bytes.find(address + static_cast<uint32_t>(i));
      if (found == f.bytes.end()) return false;
      out[i] = found->second;
    }
    return true;
  }
  Snapshot Run() { return Capture(Read, this, target); }
};

void TestValuesAndLists() {
  Fixture f;
  f.S16(0x4000 + 268, -32768); f.S16(0x4000 + 270, 32767);
  f.S16(0x4000 + 364, -123); f.S16(0x4000 + 366, 456);
  f.ElementAt(0x5000, 8); f.U32(0x4000 + 108, 0x5000);
  f.U32(0x5000 + 96, 0x4000);
  f.ElementAt(0x6000, 9); f.U32(0x4000 + 96, 0x6000);
  f.U32(0x8000 + 1244, 0x9000); f.FocusAt(0x9000, 8, 0x9020, 0);
  f.FocusAt(0x9020, 9, 0, 7);
  f.U32(0x8000 + 1256, 0x9040); f.FocusAt(0x9040, 10, 0, 1);
  const auto s = f.Run();
  Check(s.disposition == Status::Complete, "valid fixture complete");
  Check(s.element.local_width == 20 && s.element.local_height == 60 &&
        s.element.getter_width == 40 && s.element.getter_height == 100 &&
        s.element.render_width == 60 && s.element.render_height == 140 &&
        s.element.local_scale_x == 2 && s.element.getter_scale_x == 4 &&
        s.element.render_scale_x == 6,
        "local, getter and renderer scale families remain distinct");
  Check(s.element.local_x == -32768 * 0.1f && s.element.local_y == 32767 * 0.1f &&
        s.element.global_x == -123 * 0.1f, "BE signed short position conversion");
  Check(s.child_count == 1 && s.children[0].id == 8 && s.ancestor_count == 1 &&
        s.ancestry[0].id == 9, "direct children and parent ancestry");
  Check(s.focus_count == 3 && s.focus[1].exclusion == 7 && s.focus[2].slot == 3,
        "all focus slots retain exclusion byte");
  Check(f.scalar_reads == 1, "position scalar sampled once");
  Check(s.mapping_status == Status::Complete && s.ui_origin_x == -3.5f &&
        s.ui_origin_y == 8.25f && s.ui_multiplier == 1.75f &&
        s.draw_width == 1200 && s.draw_height == 700 &&
        s.scissor_width == 1198 && s.scissor_height == 698, "independent mapping globals");
  for (uint32_t address : {0x82803a04u, 0x82803a08u, 0x826e63a4u, 0x827f1e38u,
                           0x827f1e3cu, 0x827f9448u, 0x827f944cu}) {
    Check(f.reads_by_address[address] == 1, "mapping globals sampled once each");
  }
}

void TestLookup() {
  Fixture f;
  f.Node(0x2024, 3, 0x5000, 0x2100); f.Node(0x2100, 7, 0x4000, 0);
  Check(f.Run().lookup_status == Status::Complete, "collision chain lookup");
  f.Node(0x2100, 7, 0, 0); f.Node(0x3024, 7, 0x4000, 0);
  Check(f.Run().element.address == 0x4000, "fallback second table");
  f.Node(0x2024, 7, 0, 0x2100); f.Node(0x2100, 7, 0x4000, 0);
  f.Node(0x3024, 7, 0, 0);
  Check(f.Run().lookup_status == Status::Complete, "zero rejected continues collision chain");
  f.bytes[0x1100 + 21] = 1;
  Check(f.Run().lookup_status == Status::Missing, "accepted zero stops first chain and falls back");
  f.Node(0x3024, 7, 0, 0x3100); f.Node(0x3100, 7, 0x4000, 0);
  Check(f.Run().lookup_status == Status::Complete, "second table rejected zero continues");
  f.bytes[0x1200 + 21] = 1;
  Check(f.Run().lookup_status == Status::Missing, "accepted zero stops second chain");
  f.U32(0x82750290, 0);
  Check(f.Run().lookup_status == Status::Unavailable, "null registry unavailable");
}

void TestFailures() {
  { Fixture f; f.bytes.erase(0x82803a04); const auto s = f.Run(); Check(s.mapping_status == Status::Unreadable && s.element.status == Status::Complete && s.disposition == Status::Partial && s.scissor_height == 698, "mapping read failure does not suppress element or later mapping reads"); }
  { Fixture f; f.F32(0x82803a08, std::numeric_limits<float>::infinity()); Check(f.Run().mapping_status == Status::NonFinite, "nonfinite mapping origin"); }
  { Fixture f; f.F32(0x826e63a4, std::numeric_limits<float>::quiet_NaN()); Check(f.Run().mapping_status == Status::NonFinite, "nonfinite mapping multiplier"); }
  { Fixture f; f.F32(0x826e63a4, -1); Check(f.Run().mapping_status == Status::Malformed, "mapping multiplier positive"); }
  { Fixture f; f.U32(0x827f1e38, 0); Check(f.Run().mapping_status == Status::Malformed, "mapping draw extent nonzero"); }
  { Fixture f; f.U32(0x827f944c, 0); Check(f.Run().mapping_status == Status::Malformed, "mapping scissor extent nonzero"); }
  { Fixture f; f.U32(0x827f1e38, 0x80000000u); const auto s = f.Run(); Check(s.mapping_status == Status::Malformed && s.draw_width == 0x80000000u, "signed mapping extent preserves invalid raw value"); }
  { Fixture f; f.U32(0x4000 + 40, 99); const auto s = f.Run(); Check(s.element.status == Status::Malformed && s.child_count == 0 && s.ancestor_count == 0, "lookup value identity mismatch"); }
  { Fixture f; f.ElementAt(0x5000, 8); f.U32(0x4000 + 108, 0x5000); const auto s = f.Run(); Check(s.children_status == Status::Malformed && s.children[0].status == Status::Malformed && s.disposition == Status::Partial, "child owner mismatch"); }
  { Fixture f; f.U32(0x1100, 32); Check(f.Run().lookup_status == Status::Malformed, "bad exponent"); }
  { Fixture f; f.U32(0x1104, 0xfffffff0); Check(f.Run().lookup_status == Status::Overflow, "bucket overflow"); }
  { Fixture f; f.U32(0x2028, 0xfffffff0); Check(f.Run().element.status == Status::Overflow, "field overflow"); }
  { Fixture f; f.bytes.erase(0x4000 + 40); Check(f.Run().element.status == Status::Unreadable, "element read failure"); }
  { Fixture f; f.throws = true; Check(f.Run().lookup_status == Status::CallbackException, "throwing callback contained"); }
  { Fixture f; f.F32(0x4000 + 408, std::numeric_limits<float>::infinity()); Check(f.Run().element.status == Status::NonFinite, "nonfinite input"); }
  { Fixture f; f.F32(0x4000 + 408, std::numeric_limits<float>::max()); Check(f.Run().element.status == Status::NonFinite, "multiplication overflow"); }
  { Fixture f; f.F32(0x4000 + 412, -1); Check(f.Run().element.status == Status::NegativeDimension, "negative dimension"); }
  { Fixture f; f.F32(0x4000 + 372, std::numeric_limits<float>::infinity()); Check(f.Run().element.status == Status::NonFinite, "nonfinite render scale"); }
  { Fixture f; f.F32(0x4000 + 376, std::numeric_limits<float>::max()); Check(f.Run().element.status == Status::NonFinite, "render dimension overflow"); }
  { Fixture f; f.F32(0x4000 + 372, -1); const auto s = f.Run(); Check(s.element.status == Status::Complete && s.element.render_width == -10, "negative render scale preserves signed product"); }
  { Fixture f; f.F32(0x82000bf4, std::numeric_limits<float>::quiet_NaN()); Check(f.Run().scalar_status == Status::NonFinite, "invalid scalar"); }
  { Fixture f; f.Node(0x2024, 1, 0, 0x2024); Check(f.Run().lookup_status == Status::Cycle, "registry cycle"); }
  { Fixture f; f.U32(0x4000 + 108, 0x4000); Check(f.Run().children_status == Status::Cycle, "child cycle"); }
  { Fixture f; f.U32(0x4000 + 96, 0x4000); Check(f.Run().ancestry_status == Status::Cycle, "parent cycle"); }
  { Fixture f; f.U32(0x8000 + 1244, 0x9000); f.FocusAt(0x9000, 7, 0x9000, 0); Check(f.Run().focus_status[0] == Status::Cycle, "focus cycle"); }
  Check(Capture(nullptr, nullptr, 7).disposition == Status::Unavailable, "null callback unavailable");
}

void TestSpriteClip() {
  Fixture f;
  const auto text = f.Run();
  Check(text.element.sprite_clip_status == Status::Unavailable &&
        f.reads_by_address[0x4000 + 456] == 0, "non-sprite subtype never reads wrapper");
  f.U32(0x4000 + 28, 0xb12b510a);
  Check(f.Run().element.sprite_clip_status == Status::Unreadable, "sprite wrapper unreadable");
  f.U32(0x4000 + 456, 0);
  Check(f.Run().element.sprite_clip_status == Status::Unavailable, "null wrapper unavailable");
  f.U32(0x4000 + 456, 0xa001); f.U32(0xa001 + 28, 0);
  Check(f.Run().element.sprite_clip_status == Status::Unavailable, "null inner unavailable");
  f.U32(0xa001 + 28, 0xa101); f.U32(0xa101 + 28, 0);
  Check(f.Run().element.sprite_clip_status == Status::Missing, "null clip explicitly unbounded");
  f.U32(0xa101 + 28, 0xa201);
  f.U32(0xa201 + 4, std::bit_cast<uint32_t>(int32_t(-11)));
  f.U32(0xa201 + 8, std::bit_cast<uint32_t>(int32_t(-22)));
  f.U32(0xa201 + 12, 33); f.U32(0xa201 + 16, 44);
  const auto clip = f.Run();
  Check(clip.element.sprite_clip_status == Status::Complete && clip.element.clip_left == -11 &&
        clip.element.clip_top == -22 && clip.element.clip_width == 33 &&
        clip.element.clip_height == 44, "unaligned signed clip rectangle preserved");
  f.U32(0xa201 + 12, 0xffffffffu);
  Check(f.Run().element.sprite_clip_status == Status::NegativeDimension, "negative clip width invalid");
  f.U32(0xa101 + 28, 0xfffffffcu);
  Check(f.Run().element.sprite_clip_status == Status::Overflow, "clip field address overflow");
}

void TestLimits() {
  { Fixture f; f.U32(0x4000 + 108, 0x10000);
    for (uint32_t i = 0; i < 33; ++i) {
      f.ElementAt(0x10000 + i * 0x200, i);
      f.U32(0x10000 + i * 0x200 + 96, 0x4000);
      f.U32(0x10000 + i * 0x200 + 120, i == 32 ? 0 : 0x10000 + (i + 1) * 0x200);
    }
    const auto s = f.Run(); Check(s.child_count == 32 && s.children_status == Status::Truncated && s.disposition == Status::Partial, "children bounded");
  }
  { Fixture f; f.U32(0x4000 + 96, 0x10000);
    for (uint32_t i = 0; i < 9; ++i) {
      f.ElementAt(0x10000 + i * 0x200, i);
      f.U32(0x10000 + i * 0x200 + 96, i == 8 ? 0 : 0x10000 + (i + 1) * 0x200);
    }
    const auto s = f.Run(); Check(s.ancestor_count == 8 && s.ancestry_status == Status::Truncated, "ancestry bounded");
  }
  { Fixture f; f.U32(0x8000 + 1244, 0x10000);
    for (uint32_t i = 0; i < 65; ++i) f.FocusAt(0x10000 + i * 32, i, i == 64 ? 0 : 0x10000 + (i + 1) * 32, 0);
    const auto s = f.Run(); Check(s.focus_count == 64 && s.focus_status[0] == Status::Truncated && s.focus_status[1] == Status::Complete, "focus global budget preserves empty slots");
  }
  { Fixture f; f.Node(0x2024, 1, 0, 0x10000);
    for (uint32_t i = 0; i < 128; ++i) f.Node(0x10000 + i * 16, 1, 0, i == 127 ? 0 : 0x10000 + (i + 1) * 16);
    Check(f.Run().lookup_status == Status::Truncated, "registry collision budget");
  }
}

void TestSuppressionAndSignedScale() {
  Fixture f;
  f.ElementAt(0x5000, 8); f.U32(0x4000 + 108, 0x5000);
  f.U32(0x5000 + 96, 0x4000);
  f.ElementAt(0x6000, 9); f.U32(0x4000 + 96, 0x6000);
  auto s = f.Run();
  Check(s.element.suppression_status == Status::Complete &&
        !s.element.inherited_suppressed &&
        s.children[0].suppression_status == Status::Complete &&
        !s.children[0].inherited_suppressed &&
        s.ancestry[0].suppression_status == Status::Complete,
        "complete unflagged hierarchy is not inherited-suppressed");
  f.U32(0x6000 + 8, 0x00400000);
  s = f.Run();
  Check(s.element.inherited_suppressed && s.children[0].inherited_suppressed &&
        s.ancestry[0].inherited_suppressed, "ancestor suppression propagates");
  f.U32(0x6000 + 8, 0); f.U32(0x5000 + 8, 0x00400000);
  s = f.Run();
  Check(!s.element.inherited_suppressed && s.children[0].inherited_suppressed &&
        !s.ancestry[0].inherited_suppressed, "child suppression does not propagate upward");
  f.U32(0x5000 + 8, 0); f.U32(0x6000 + 96, 0x4000);
  s = f.Run();
  Check(s.element.suppression_status == Status::Cycle &&
        s.children[0].suppression_status == Status::Cycle &&
        s.ancestry[0].suppression_status == Status::Cycle,
        "cycle cannot establish clear suppression");
  f.U32(0x6000 + 8, 0x00400000);
  s = f.Run();
  Check(s.element.suppression_status == Status::Complete &&
        s.element.inherited_suppressed && s.children[0].inherited_suppressed,
        "positive witness remains conclusive before cycle");
  f.U32(0x6000 + 8, 0); f.U32(0x6000 + 96, 0);
  f.bytes.erase(0x6000 + 8);
  s = f.Run();
  Check(s.element.suppression_status == Status::Unreadable &&
        s.children[0].suppression_status == Status::Unreadable,
        "unreadable ancestor cannot establish clear suppression");
  f.U32(0x4000 + 8, 0x00400000);
  s = f.Run();
  Check(s.element.inherited_suppressed && s.children[0].inherited_suppressed,
        "target flag proves suppression despite unreadable parent");
  f.U32(0x4000 + 8, 0); f.U32(0x6000 + 8, 0x00400000);
  f.F32(0x6000 + 408, std::numeric_limits<float>::quiet_NaN());
  s = f.Run();
  Check(s.ancestry[0].status == Status::NonFinite &&
        s.ancestry[0].hierarchy_status == Status::Complete &&
        s.element.inherited_suppressed, "bad geometry does not erase read flag evidence");
  f.U32(0x6000 + 8, 0);
  s = f.Run();
  Check(s.element.suppression_status == Status::NonFinite,
        "stopped ancestry remains unknown even with readable unflagged prefix");
  f.F32(0x6000 + 408, 10); f.U32(0x5000 + 96, 0x7000);
  s = f.Run();
  Check(s.children[0].suppression_status == Status::Malformed,
        "foreign child cannot inherit the captured target chain");

  Fixture signed_scale;
  for (uint32_t offset : {196u, 200u, 372u, 376u, 380u, 384u})
    signed_scale.F32(0x4000 + offset, -2);
  s = signed_scale.Run();
  Check(s.disposition == Status::Complete && s.element.local_width == -20 &&
        s.element.local_height == -40 && s.element.render_width == -20 &&
        s.element.render_height == -40 && s.element.getter_width == -20 &&
        s.element.getter_height == -40, "all signed scale products retained without hit-box inference");

  Fixture deep;
  deep.U32(0x4000 + 96, 0x10000);
  for (uint32_t i = 0; i < 9; ++i) {
    deep.ElementAt(0x10000 + i * 0x200, i);
    deep.U32(0x10000 + i * 0x200 + 96, i == 8 ? 0 : 0x10000 + (i + 1) * 0x200);
  }
  s = deep.Run();
  Check(s.element.suppression_status == Status::Truncated,
        "truncated ancestry cannot establish clear suppression");
  deep.U32(0x10000 + 7 * 0x200 + 8, 0x00400000);
  s = deep.Run();
  Check(s.element.suppression_status == Status::Complete && s.element.inherited_suppressed,
        "last admitted ancestor flag is conclusive before truncation");
  Check(deep.reads_by_address[0x10000 + 8 * 0x200 + 8] == 0,
        "suppression adds no guest reads beyond the capture budget");
}
}  // namespace

int main() {
  TestValuesAndLists(); TestLookup(); TestFailures(); TestSpriteClip(); TestLimits();
  TestSuppressionAndSignedScale();
  std::cout << "retail_ui_probe_test: passed\n";
}
