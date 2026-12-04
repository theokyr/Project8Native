#include "retail_ui_probe.h"

#include <cstdlib>
#include <iostream>
#include <map>
#include <stdexcept>
#include <utility>

namespace {
using namespace thps8::retail_ui;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_membership_test: " << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  static constexpr uint32_t root = 0x20000, root_id = 7;
  std::map<uint32_t, uint8_t> bytes;
  std::map<uint32_t, size_t> touched;
  bool throws = false;
  size_t reads = 0;

  Fixture() {
    U32(0x82750290, 0x1000);
    Fill(0x1000, 16); U32(0x1008, 0x1100);
    Fill(0x1100, 24); U32(0x1100, 10); U32(0x1104, 0x10000);
    Fill(0x10000, 1024 * 12);
    Sprite(root, root_id);
  }
  void Fill(uint32_t address, size_t count) {
    for (size_t i = 0; i < count; ++i) bytes[address + uint32_t(i)] = 0;
  }
  void U32(uint32_t address, uint32_t value) {
    for (uint32_t i = 0; i < 4; ++i) bytes[address + i] = uint8_t(value >> (24 - 8 * i));
  }
  void Register(uint32_t address, uint32_t id) {
    const auto bucket = 0x10000 + (id & 1023) * 12;
    U32(bucket, id); U32(bucket + 4, address); U32(bucket + 8, 0);
  }
  void Element(uint32_t address, uint32_t id, uint32_t type, uint32_t vtable) {
    Fill(address, 480); U32(address, vtable);
    U32(address + 28, type); U32(address + 40, id); Register(address, id);
  }
  uint32_t Sprite(uint32_t address, uint32_t id) {
    Element(address, id, 0xb12b510a, 0x8201d03c);
    const uint32_t wrapper = 0x500000 + id * 128;
    const uint32_t primitive = 0x600000 + id * 128;
    U32(address + 456, wrapper); U32(wrapper, 0x82016f30);
    U32(wrapper + 28, primitive); U32(primitive, 0x8201b038);
    return primitive;
  }
  uint32_t Text(uint32_t address, uint32_t id, uint32_t count, bool shadow) {
    Element(address, id, 0x5200dfb6, 0x8201d0b0);
    const uint32_t array = 0x700000 + id * 256;
    U32(address + 468, count); U32(address + 460, array);
    U32(address + 464, array + 128); bytes[address + 476] = shadow;
    for (uint32_t role = 0; role < (shadow ? 2u : 1u); ++role) {
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t backend = 0x800000 + id * 8192 + (role * 32 + i) * 128;
        const uint32_t primitive = backend + 80;
        U32(array + role * 128 + i * 4, backend);
        U32(backend, 0x82016384); U32(backend + 76, primitive);
        U32(primitive, 0x820172b0);
      }
    }
    return array;
  }
  static bool Read(void* context, uint32_t address, void* destination, size_t count) {
    auto& f = *static_cast<Fixture*>(context);
    ++f.reads;
    if (f.throws) throw std::runtime_error("synthetic membership read failure");
    auto* output = static_cast<uint8_t*>(destination);
    for (size_t i = 0; i < count; ++i) {
      ++f.touched[address + uint32_t(i)];
      const auto found = f.bytes.find(address + uint32_t(i));
      if (found == f.bytes.end()) return false;
      output[i] = found->second;
    }
    return true;
  }
  MembershipScan Run() { return CaptureMembership(Read, this, root_id); }
  void Reject(const char* message) {
    const auto scan = Run();
    Check(scan.status != Status::Complete, message);
    Check(MatchPrimitive(scan, 0x600000 + root_id * 128).status != Status::Complete,
          "incomplete scope never grants a match from its valid prefix");
    Check(reads < 100000, "malformed fixture traversal remains bounded");
  }
};

void Values() {
  Fixture f;
  const auto sprite = f.Run();
  Check(sprite.status == Status::Complete && sprite.root_id == Fixture::root_id &&
        sprite.elements == 1 && sprite.count == 1, "one sprite scope complete");
  const auto match = MatchPrimitive(sprite, 0x600000 + Fixture::root_id * 128);
  Check(match.status == Status::Complete && match.member.id == Fixture::root_id &&
        match.member.element == Fixture::root && match.member.parent == 0 &&
        match.member.role == PrimitiveRole::Sprite && match.member.index == 0,
        "sprite chain preserves current element identity and role");
  Check(MatchPrimitive(sprite, 123).status != Status::Complete &&
        MatchPrimitive(sprite, 0).status != Status::Complete, "unknown and null primitives rejected");
  Check(f.touched[0x82750290] >= 2, "root identity receives a fresh registry lookup");

  f.Text(0x20200, 8, 2, true);
  f.U32(Fixture::root + 108, 0x20200); f.U32(0x20200 + 96, Fixture::root);
  const auto scan = f.Run();
  Check(scan.status == Status::Complete && scan.elements == 2 && scan.count == 5,
        "sprite parent plus primary and shadow text members");
  for (uint32_t role = 0; role < 2; ++role) {
    for (uint32_t i = 0; i < 2; ++i) {
      const auto primitive = 0x800000 + 8 * 8192 + (role * 32 + i) * 128 + 80;
      const auto text = MatchPrimitive(scan, primitive);
      Check(text.status == Status::Complete && text.member.id == 8 &&
            text.member.element == 0x20200 && text.member.parent == Fixture::root &&
            text.member.index == i && text.member.role ==
                (role ? PrimitiveRole::TextShadow : PrimitiveRole::TextPrimary),
            "text chain preserves parent, array role and index");
    }
  }
}

void StaleArrays() {
  { Fixture f; f.Text(Fixture::root, Fixture::root_id, 0, true);
    f.U32(Fixture::root + 460, 0xdead0000); f.U32(Fixture::root + 464, 0xbeef0000);
    f.bytes.erase(Fixture::root + 476);
    const auto scan = f.Run();
    Check(scan.status == Status::Complete && scan.count == 0 &&
          f.touched[0xdead0000] == 0 && f.touched[0xbeef0000] == 0 &&
          f.touched[Fixture::root + 460] == 0 && f.touched[Fixture::root + 464] == 0 &&
          f.touched[Fixture::root + 476] == 0,
          "zero count does not read stale array fields or shadow flag"); }
  { Fixture f; f.Text(Fixture::root, Fixture::root_id, 1, false);
    f.U32(Fixture::root + 464, 0xbeef0000);
    const auto scan = f.Run();
    Check(scan.status == Status::Complete && scan.count == 1 &&
          f.touched[0xbeef0000] == 0 && f.touched[Fixture::root + 464] == 0,
          "disabled shadow never reads its stale array field"); }
  for (uint32_t count : {33u, 0xffffffffu, 0x80000000u}) {
    Fixture f; f.Text(Fixture::root, Fixture::root_id, 0, true);
    f.U32(Fixture::root + 468, count); f.U32(Fixture::root + 460, 0xdead0000);
    f.U32(Fixture::root + 464, 0xbeef0000); f.Reject("invalid signed text count rejected");
    Check(f.touched[0xdead0000] == 0 && f.touched[0xbeef0000] == 0,
          "invalid count is rejected before touching arrays");
  }
}

void BadChains() {
  for (uint32_t location : {Fixture::root, Fixture::root + 28,
                           0x500000 + Fixture::root_id * 128,
                           0x600000 + Fixture::root_id * 128}) {
    Fixture f; f.U32(location, 0); f.Reject("sprite concrete type/vtable mismatch rejected");
  }
  for (uint32_t location : {Fixture::root + 456,
                           0x500000 + Fixture::root_id * 128 + 28}) {
    Fixture f; f.U32(location, 0); f.Reject("missing sprite chain rejected");
  }
  const uint32_t backend = 0x800000 + Fixture::root_id * 8192;
  for (uint32_t location : {Fixture::root, Fixture::root + 28, backend, backend + 80}) {
    Fixture f; f.Text(Fixture::root, Fixture::root_id, 1, false);
    f.U32(location, 0); f.Reject("text concrete type/vtable mismatch rejected");
  }
  for (uint32_t location : {Fixture::root + 460,
                           0x700000 + Fixture::root_id * 256, backend + 76}) {
    Fixture f; f.Text(Fixture::root, Fixture::root_id, 1, false);
    f.U32(location, 0); f.Reject("missing nonempty text chain rejected");
  }
  { Fixture f; f.bytes.erase(Fixture::root + 40); f.Reject("unreadable identity rejected"); }
  { Fixture f; f.throws = true; f.Reject("throwing reader contained"); }
  { Fixture f; f.U32(Fixture::root + 456, 0xfffffffcu);
    f.U32(0xfffffffcu, 0x82016f30); f.Reject("wrapper field overflow rejected"); }
  { Fixture f; f.Text(Fixture::root, Fixture::root_id, 2, false);
    f.U32(Fixture::root + 460, 0xfffffffcu);
    f.U32(0xfffffffcu, backend); f.Reject("text array index overflow rejected"); }
  Check(CaptureMembership(nullptr, nullptr, Fixture::root_id).status != Status::Complete,
        "null reader cannot produce a complete scope");
}

void TopologyAndRegistry() {
  for (const auto pair : {std::pair{0xa13adbb7u, 0x8201d134u},
                          std::pair{0x5b9da842u, 0x8201cf04u},
                          std::pair{0x130ef802u, 0x8201ce24u},
                          std::pair{0xccded1e1u, 0x8201ce24u},
                          std::pair{0x40d92263u, 0x8201d084u}}) {
    Fixture f; f.Element(Fixture::root, Fixture::root_id, pair.first, pair.second);
    const auto scan = f.Run();
    Check(scan.status == Status::Complete && scan.elements == 1 && scan.count == 0,
          "exact allowlisted container pair accepted without primitive reads");
    f.U32(Fixture::root, pair.second + 4); f.Reject("container vtable mismatch rejected");
  }
  { Fixture f; f.Element(Fixture::root, Fixture::root_id, 0x40d92263, 0x8201d084);
    f.U32(Fixture::root + 460, 0xdead0000); f.U32(Fixture::root + 468, 0xffffffff);
    f.Text(0x20200, 8, 1, false);
    f.U32(Fixture::root + 108, 0x20200); f.U32(0x20200 + 96, Fixture::root);
    const auto scan = f.Run();
    Check(scan.status == Status::Complete && scan.elements == 2 && scan.count == 1 &&
          scan.members[0].id == 8 && f.touched[Fixture::root + 460] == 0 &&
          f.touched[Fixture::root + 468] == 0,
          "text composite traverses ordinary text children without borrowing their layout"); }
  { Fixture f; f.U32(Fixture::root + 40, 99); f.Reject("root registry ID mismatch rejected"); }
  { Fixture f; f.U32(Fixture::root + 120, 0x20200); f.Reject("root sibling slice rejected"); }
  { Fixture f; f.U32(Fixture::root + 96, Fixture::root); f.Reject("self parent rejected"); }
  { Fixture f; f.U32(Fixture::root + 108, Fixture::root); f.Reject("self child rejected"); }
  for (int failure = 0; failure < 4; ++failure) {
    Fixture f; f.Sprite(0x20200, 8);
    f.U32(Fixture::root + 108, 0x20200); f.U32(0x20200 + 96, Fixture::root);
    if (failure == 0) f.U32(0x20200 + 120, 0x20200);
    if (failure == 1) f.U32(0x20200 + 96, 0x9999);
    if (failure == 2) f.Register(0x20400, 8);
    if (failure == 3) f.U32(0x20200 + 28, 0x12345678);
    f.Reject("sibling cycle, broken parent, registry replacement or unknown type rejected");
  }
  { Fixture f; f.Sprite(0x20200, 8); f.Sprite(0x20400, 9);
    f.U32(Fixture::root + 108, 0x20200); f.U32(0x20200 + 96, Fixture::root);
    f.U32(0x20200 + 108, 0x20400); f.U32(0x20400 + 96, 0x20200);
    f.U32(0x20400 + 108, Fixture::root); f.Reject("descendant ancestor cycle rejected"); }
}

void BoundsAndAmbiguity() {
  { Fixture f;
    for (uint32_t i = 1; i < 257; ++i) {
      const uint32_t address = Fixture::root + i * 512;
      f.Sprite(address, Fixture::root_id + i); f.U32(address + 96, Fixture::root);
      if (i == 1) f.U32(Fixture::root + 108, address);
      else f.U32(address - 512 + 120, address);
      if (i == 255) {
        const auto scan = f.Run();
        Check(scan.status == Status::Complete && scan.elements == 256 && scan.count == 256,
              "exact tree capacity accepted");
      }
    }
    f.Reject("tree capacity plus one rejected"); }
  { Fixture f;
    for (uint32_t i = 0; i < 9; ++i) {
      const uint32_t address = Fixture::root + i * 512;
      f.Text(address, Fixture::root_id + i, 32, true);
      if (i) {
        f.U32(address + 96, Fixture::root);
        if (i == 1) f.U32(Fixture::root + 108, address);
        else f.U32(address - 512 + 120, address);
      }
      if (i == 7) {
        const auto scan = f.Run();
        Check(scan.status == Status::Complete && scan.count == 512,
              "exact membership capacity and text count accepted");
      }
    }
    f.Reject("membership capacity plus one element rejected"); }
  Fixture f; auto scan = f.Run(); const auto primitive = scan.members[0].primitive;
  scan.members[1] = scan.members[0]; scan.count = 2;
  Check(MatchPrimitive(scan, primitive).status != Status::Complete,
        "duplicate primitive claims are ambiguous even with identical metadata");
  scan.count = 1; scan.status = Status::Partial;
  Check(MatchPrimitive(scan, primitive).status != Status::Complete,
        "incomplete scope cannot validate an apparently unique primitive");
  scan.status = Status::Complete; scan.count = scan.members.size() + 1;
  Check(MatchPrimitive(scan, primitive).status != Status::Complete,
        "malformed host-side member count rejected without indexing outside capacity");
}
}  // namespace

int main() {
  Values(); StaleArrays(); BadChains(); TopologyAndRegistry(); BoundsAndAmbiguity();
  std::cout << "retail UI membership tests passed\n";
}
