#include "resource_job_region_scan.h"
#include <cstdlib>
#include <iostream>
#include <unordered_map>

void Check(bool condition, const char* message) {
  if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
int main() {
  std::unordered_map<std::uint32_t, std::uint32_t> words{
    {0x1000, 0x2000}, {0x2028, 0x8222E630}, {0x1030, 0x3000},
    {0x300C, 0x4000}, {0x4024, 0x5000}, {0x405C, 0x01000000},
    {0x500C, 0x6000}, {0x6000, 0x00040000}, {0x600C, 0x7000},
    {0x7014, 0xA123},
  };
  auto read = [&](std::uint32_t a, std::uint32_t& v) {
    const auto it = words.find(a); v = it == words.end() ? 0 : it->second;
    return true;
  };
  auto scan = [&] { return thps::retirement_trace::ScanMaterialRegion(
      0x1000, 0xA000, 0xB000, read); };
  auto r = scan();
  Check(r.valid && r.used && r.nodes == 1, "live mesh material must pin owner");
  thps::retirement_trace::VisitMaterialRegion(0x1000, 0xA000, 0xB000, read,
      [&](std::uint32_t packet) { words[packet] &= 0xFFFF; });
  Check(scan().valid && !scan().used, "closed owner admits no new mesh borrow");
  Check(words[0x4024] == 0x5000 && words[0x500C] == 0x6000,
        "closing a command preserves list structure");
  words[0x6000] = 0x00040000;
  words[0x7014] = 0xB000;
  Check(scan().valid && !scan().used, "exclusive allocation end");
  words[0x7014] = 0xA123; words[0x405C] = 0;
  Check(scan().valid && !scan().used, "disabled pass's stale nodes are not consumers");
  words[0x405C] = 0x01000000; words[0x6000] = 0x01000000;
  Check(scan().valid && !scan().used, "known non-mesh command does not alias draw layout");
  words[0x6000] = 0x00FF0000;
  Check(!scan().valid, "unknown command cannot certify absence");
  words[0x6000] = 0x00040000; words[0x5004] = 0x5000;
  Check(!scan().valid, "cyclic node list is bounded and invalid");
  words[0x5004] = 0; words[0x1004] = 0x1000;
  Check(!scan().valid, "cyclic job list is invalid");
  words[0x1004] = 0; words[0x2028] = 0xDEADBEEF;
  Check(!scan().valid, "unknown getter cannot authorize retirement");

  words[0x2028] = 0x8222E630; words[0x5004] = 0x5100;
  words[0x510C] = 0x6100; words[0x6100] = 0x00FF0000;
  unsigned writes = 0;
  auto write = [&](std::uint32_t a, std::uint32_t v) {
    ++writes; words[a] = v; return true;
  };
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read, write);
  Check(!r.valid && writes == 0 && words[0x6000] == 0x00040000,
        "invalid later command prevents any earlier command mutation");
  words[0x5004] = 0; words[0x6000] = 0x0004D5D5;
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, false, read, write);
  Check(r.valid && r.used && writes == 0, "open owner is observational");
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read, write);
  Check(r.valid && r.closed && !r.used && words[0x6000] == 0xD5D5,
        "closing changes only command type and preserves flags");
  words[0x6000] = 0x00040000;
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read,
      [](std::uint32_t, std::uint32_t) { return false; });
  Check(!r.valid && r.used && !r.closed, "failed write cannot release a lease");
  Check(r.failure == 8 && r.address == 0x6000, "failed write identifies packet");
  words[0x6000] = 0x00A00000;
  r = scan();
  Check(!r.valid && r.failure == 7 && r.address == 0x6000 && r.detail == 160,
        "unclassified command identifies its type and packet");
  words[0x6000] = 0x00040000;
  r = thps::retirement_trace::ScanMaterialRegion(0x1000, 0xA000, 0xB000,
      [&](std::uint32_t a, std::uint32_t& v) {
        return a != 0x7014 && read(a, v);
      });
  Check(!r.valid && r.failure == 4 && r.address == 0x7014,
        "failed material read identifies the actual field");

  words[0x6000] = 0x00600002; words[0x6010] = 0x8000;
  words[0x8000] = 0x9000; words[0x9034] = 0x82339058;
  words[0x9018] = 0x82338DE8; words[0x87AC] = 0xA123;
  // Deliberately no mesh packet+12 draw: type 96 has its own descriptor.
  words[0x600C] = 0;
  r = scan();
  Check(r.valid && r.used, "type-96 material pins the owner via object+1964");
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read, write);
  Check(r.valid && r.closed && words[0x6000] == 2,
        "type-96 owner borrow closes without changing flags");
  words[0x6000] = 0x00600002; words[0x87AC] = 0xC123;
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read, write);
  Check(r.valid && !r.used && words[0x6000] == 0x00600002,
        "unrelated type-96 callback remains admitted during unload");
  words[0x87A0] = 0xA234;
  Check(scan().valid && scan().used, "type-96 vertex storage pins its owner");
  words[0x87A0] = 0; words[0x9034] = 0x823E9700;
  r = scan();
  Check(!r.valid && r.failure == 9, "unknown object callback cannot release a lease");

  using thps::retirement_trace::ClosedCommandUse;
  using thps::retirement_trace::RejectClosedCommand;
  auto rejected = [&](bool closed, std::uint32_t packet) {
    return RejectClosedCommand(ClosedCommandUse(
        closed, packet, 0xA000, 0xB000, read));
  };
  Check(rejected(true, 0x6000) && !rejected(false, 0x6000),
        "unknown callback is withheld only while owner admission is closed");
  words[0x6000] = 0x00040000; words[0x600C] = 0x7000;
  words[0x5004] = 0x5100; words[0x6100] = 0x00FF0000;
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read, write);
  Check(!r.valid && words[0x6000] == 0x00040000 && rejected(true, 0x6000),
        "unknown sibling prevents mutation but not worker rejection of retired material");
  words[0x7014] = 0xC123;
  Check(!rejected(true, 0x6000), "unrelated mesh remains admitted during unload");
  unsigned reads = 0;
  r = ClosedCommandUse(false, 0x6000, 0xA000, 0xB000,
      [&](std::uint32_t, std::uint32_t&) { ++reads; return false; });
  Check(!RejectClosedCommand(r) && !reads,
        "open admission adds no pointer reads or invalid-pointer fallback");
  for (auto packet : {0xA123u, 0x6000u}) {
    words[0x600C] = 0xA234;
    r = ClosedCommandUse(true, packet, 0xA000, 0xB000,
        [&](std::uint32_t a, std::uint32_t& value) {
          Check(a < 0xA000 || a >= 0xB000, "never dereference retired storage");
          return read(a, value);
        });
    Check(r.valid && r.used, "owner packet/draw is rejected before reading its fields");
  }
  words[0x5004] = 0; words[0x500C] = 0xA123; writes = 0;
  r = thps::retirement_trace::ClassifyMaterialRegion(
      0x1000, 0xA000, 0xB000, true, read, write);
  Check(!r.valid && r.used && !r.closed && !writes,
        "publication never edits a command in storage being retired or reloaded");
}
