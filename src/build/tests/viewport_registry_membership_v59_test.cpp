#include "viewport_registry_membership_v59.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <vector>

using namespace thps8::viewport_registry_membership_v59;
namespace {
void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}
struct Context { std::array<std::uint64_t, 64> words{}; };
struct Fixture {
  std::map<std::uint32_t, std::uint32_t> pre, post;
  std::map<std::uint32_t, std::uint32_t> pre_second, post_second;
  bool after = false;
  bool fail_read = false;
  bool unstable_pre = false, unstable_post = false;
  std::set<std::uint32_t> failed_addresses;
  std::array<std::array<std::uint32_t, 3>, 4> tuple_script{};
  std::set<std::size_t> failed_tuple_reads;
  bool scripted_tuples = false;
  std::size_t tuple_read_calls = 0;
  std::uint32_t scan_number = 0;
  int original_calls = 0, read_calls = 0, sink_calls = 0;
  Context *expected_context = nullptr;
  std::uint8_t *expected_base = nullptr;
  Observation observation{};
  PrivateInsertion insertion{};
  ProducerToken producer = 0;
};
void Word(std::map<std::uint32_t, std::uint32_t> &memory,
          std::uint32_t address, std::uint32_t value) { memory[address] = value; }
void List(std::map<std::uint32_t, std::uint32_t> &memory,
          const std::vector<std::pair<std::uint32_t, std::uint32_t>> &pairs,
          std::uint32_t head = 0x1000) {
  Word(memory, kRegistryGlobal, head);
  Word(memory, kRegistryCountGlobal, static_cast<std::uint32_t>(pairs.size()));
  Word(memory, head + 0x20, pairs.empty() ? head : pairs.front().first);
  Word(memory, head + 0x24, pairs.empty() ? head : pairs.back().first);
  for (std::size_t i = 0; i < pairs.size(); ++i) {
    const auto [node, owner] = pairs[i];
    Word(memory, node, owner);
    Word(memory, node + 0x0c, owner ^ 0x55aa55aau);
    Word(memory, node + 0x10, owner ^ 0xaa55aa55u);
    Word(memory, node + 0x14, owner + 0x10203040u);
    Word(memory, node + 0x20,
         i + 1 == pairs.size() ? head : pairs[i + 1].first);
    Word(memory, node + 0x24, i == 0 ? head : pairs[i - 1].first);
  }
}
bool Read(void *opaque, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.read_calls;
  if (f.fail_read || (size != 4 && size != 12))
    return false;
  if (address == kRegistryGlobal)
    ++f.scan_number;
  const bool second_scan = (f.scan_number & 1u) == 0;
  const bool use_alternate = second_scan &&
      (f.after ? f.unstable_post : f.unstable_pre);
  const auto &memory = f.after
                           ? (use_alternate ? f.post_second : f.post)
                           : (use_alternate ? f.pre_second : f.pre);
  if (f.failed_addresses.contains(address))
    return false;
  auto *out = static_cast<std::uint8_t *>(destination);
  if (size == 12 && f.scripted_tuples) {
    const std::size_t call = f.tuple_read_calls++;
    if (call >= f.tuple_script.size() || f.failed_tuple_reads.contains(call))
      return false;
    for (std::size_t i = 0; i < 3; ++i) {
      const std::uint32_t value = f.tuple_script[call][i];
      out[i * 4] = static_cast<std::uint8_t>(value >> 24);
      out[i * 4 + 1] = static_cast<std::uint8_t>(value >> 16);
      out[i * 4 + 2] = static_cast<std::uint8_t>(value >> 8);
      out[i * 4 + 3] = static_cast<std::uint8_t>(value);
    }
    return true;
  }
  if (size == 12) {
    for (std::size_t i = 0; i < 3; ++i) {
      const auto found = memory.find(address + static_cast<std::uint32_t>(i * 4));
      if (found == memory.end())
        return false;
      const std::uint32_t value = found->second;
      out[i * 4] = static_cast<std::uint8_t>(value >> 24);
      out[i * 4 + 1] = static_cast<std::uint8_t>(value >> 16);
      out[i * 4 + 2] = static_cast<std::uint8_t>(value >> 8);
      out[i * 4 + 3] = static_cast<std::uint8_t>(value);
    }
    return true;
  }
  const auto found = memory.find(address);
  if (found == memory.end())
    return false;
  const std::uint32_t value = found->second;
  out[0] = static_cast<std::uint8_t>(value >> 24);
  out[1] = static_cast<std::uint8_t>(value >> 16);
  out[2] = static_cast<std::uint8_t>(value >> 8);
  out[3] = static_cast<std::uint8_t>(value);
  return true;
}
void Original(void *opaque, void *context, std::uint8_t *base) {
  auto &f = *static_cast<Fixture *>(opaque);
  Check(context == f.expected_context && base == f.expected_base,
        "original receives authoritative context and base");
  ++f.original_calls;
  auto &ctx = *static_cast<Context *>(context);
  for (std::size_t i = 0; i < ctx.words.size(); ++i)
    ctx.words[i] = (ctx.words[i] << (i % 9)) ^ (0x9e3779b97f4a7c15ull + i);
  f.after = true;
  f.scan_number = 0;
}
void Sink(void *opaque, Observation observation, PrivateInsertion insertion,
          ProducerToken producer) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.sink_calls;
  f.observation = observation;
  f.insertion = insertion;
  f.producer = producer;
}
CaptureOps Ops(Fixture &f) {
  return {.original_context = &f, .original = &Original,
          .read_context = &f, .read = &Read,
          .sink_context = &f, .sink = &Sink};
}
void Run(Fixture &f, std::uint64_t lr = kCanonicalCallerLr,
         std::uint64_t r4 = 1, std::uint32_t descriptor = 0x5000) {
  Context context{};
  std::array<std::uint8_t, 8> base{};
  f.expected_context = &context;
  f.expected_base = base.data();
  CaptureAroundOriginal(Ops(f), &context, base.data(), descriptor, lr, r4, 77);
}
Fixture Valid() {
  Fixture f;
  List(f.pre, {{0x2000, 0x3000}, {0x2100, 0x3100}});
  List(f.post, {{0x2000, 0x3000}, {0x2200, 0x3200}, {0x2100, 0x3100}});
  Word(f.post, 0x5000, 0x3200);
  Word(f.post, 0x5000 + 0x0c, 0x3200 ^ 0x55aa55aau);
  Word(f.post, 0x5000 + 0x10, 0x3200 ^ 0xaa55aa55u);
  Word(f.post, 0x5000 + 0x14, 0x3200 + 0x10203040u);
  return f;
}
void TestClassificationAndExactSuccess() {
  Check(ClassifyCaller(kCanonicalCallerLr) == CallerClass::Canonical &&
            ClassifyCaller(kCanonicalCallerLr + 4) == CallerClass::Other &&
            ClassifyCaller(kCanonicalCallerLr + 0x100000000ull) ==
                CallerClass::Other,
        "caller classification compares full-width LR");
  Check(ClassifyRequest(1) == RequestClass::Insert &&
            ClassifyRequest(0x100) == RequestClass::Skip &&
            ClassifyRequest(0x100000000ull) == RequestClass::Skip,
        "request classification uses only r4.low8");
  Fixture f = Valid();
  Run(f);
  const auto &o = f.observation;
  Check(f.original_calls == 1 && f.sink_calls == 1 && f.producer == 77 &&
            o.original_returned && o.caller == CallerClass::Canonical &&
            o.request == RequestClass::Insert && o.pre_valid && o.post_valid &&
            o.pre_count == 2 && o.post_count == 3 && o.count_plus_one &&
            o.exactly_one_new_pair && o.survivors_unchanged_ordered &&
            o.no_reuse && o.descriptor_read_valid &&
            o.descriptor_owner_matches && o.usable &&
            o.relation_read_valid && o.relation_nonzero &&
            o.relation_stable &&
            o.relation_survivors_unchanged_ordered &&
            o.relation_usable &&
            f.insertion.node == 0x2200 && f.insertion.owner == 0x3200 &&
            f.insertion.relation_token == (0x3200u ^ 0x55aa55aau) &&
            f.insertion.tuple_status ==
                thps8::viewport_registry_generation_tuple_v67::ProducerTupleStatus::Complete,
        "stable exact insertion produces one private pair");
}
void TestPrivateGenerationTupleDiagnostic() {
  using namespace thps8::viewport_registry_generation_tuple_v67;
  const std::array<std::uint32_t, 3> a{0x11223344u, 0u, 0xaabbccddu};
  const std::array<std::uint32_t, 3> b{0x11223344u, 1u, 0xaabbccddu};
  {
    Fixture f = Valid();
    f.scripted_tuples = true;
    f.tuple_script = {a, a, a, a};
    Run(f);
    Check(f.observation.usable && f.observation.relation_usable &&
              f.insertion.tuple_status == ProducerTupleStatus::Complete &&
              f.insertion.descriptor_tuple.word_0c == a[0] &&
              f.insertion.descriptor_tuple.word_10 == 0 &&
              f.insertion.descriptor_tuple.word_14 == a[2] &&
              f.tuple_read_calls == 4,
          "stable matching tuple is complete and zero words are valid data");
  }
  for (const std::size_t failed : {std::size_t{0}, std::size_t{2}}) {
    Fixture f = Valid();
    f.scripted_tuples = true;
    f.tuple_script = {a, a, a, a};
    f.failed_tuple_reads.insert(failed);
    Run(f);
    Check(f.observation.usable && f.observation.relation_usable &&
              f.insertion.tuple_status ==
                  ProducerTupleStatus::DescriptorReadFailed,
          "either descriptor tuple read failure is classified privately");
  }
  for (const std::size_t failed : {std::size_t{1}, std::size_t{3}}) {
    Fixture f = Valid();
    f.scripted_tuples = true;
    f.tuple_script = {a, a, a, a};
    f.failed_tuple_reads.insert(failed);
    Run(f);
    Check(f.observation.usable && f.observation.relation_usable &&
              f.insertion.tuple_status == ProducerTupleStatus::NodeReadFailed,
          "either node tuple read failure is classified privately");
  }
  {
    Fixture f = Valid();
    f.scripted_tuples = true;
    f.tuple_script = {a, a, b, a};
    Run(f);
    Check(f.observation.usable && f.observation.relation_usable &&
              f.insertion.tuple_status == ProducerTupleStatus::Unstable,
          "descriptor instability does not affect legacy usability");
  }
  {
    Fixture f = Valid();
    f.scripted_tuples = true;
    f.tuple_script = {a, a, a, b};
    Run(f);
    Check(f.observation.usable && f.observation.relation_usable &&
              f.insertion.tuple_status == ProducerTupleStatus::Unstable,
          "node instability does not affect legacy usability");
  }
  {
    Fixture f = Valid();
    f.scripted_tuples = true;
    f.tuple_script = {a, b, a, b};
    Run(f);
    Check(f.observation.usable && f.observation.relation_usable &&
              f.insertion.tuple_status ==
                  ProducerTupleStatus::DescriptorMismatch,
          "stable descriptor/node mismatch does not affect legacy usability");
  }
  {
    Fixture f = Valid();
    List(f.post, {{0x2000, 0x3000}, {0x2100, 0x3100}});
    f.scripted_tuples = true;
    Run(f);
    Check(!f.observation.exactly_one_new_pair && !f.observation.usable &&
              f.insertion.tuple_status == ProducerTupleStatus::NotObserved &&
              f.tuple_read_calls == 0,
          "tuple remains unobserved without an exact inserted pair");
  }
}
void TestRelationSurvivorCoherenceIsIndependentOfLegacyUsability() {
  {
    Fixture f = Valid();
    Word(f.post, 0x2000 + 0x0c, 0x11223344);
    Run(f);
    Check(f.observation.usable && f.observation.relation_stable &&
              !f.observation.relation_survivors_unchanged_ordered &&
              !f.observation.relation_usable &&
              f.insertion.node == 0x2200,
          "stable survivor relation change fails only relation usability");
  }
  {
    Fixture f = Valid();
    f.post_second = f.post;
    Word(f.post_second, 0x2000 + 0x0c, 0x11223344);
    f.unstable_post = true;
    Run(f);
    Check(f.observation.usable && f.observation.post_valid &&
              f.observation.relation_stable &&
              !f.observation.relation_survivors_unchanged_ordered &&
              !f.observation.relation_usable &&
              f.insertion.node == 0x2200,
          "survivor relation pass instability fails only relation usability");
  }
  {
    Fixture f = Valid();
    f.failed_addresses.insert(0x2000 + 0x0c);
    Run(f);
    Check(f.observation.usable && f.observation.post_valid &&
              f.observation.relation_stable &&
              !f.observation.relation_survivors_unchanged_ordered &&
              !f.observation.relation_usable &&
              f.insertion.node == 0x2200,
          "survivor relation read failure fails only relation usability");
  }
}
void TestRelationCaptureIsIndependentOfLegacyUsability() {
  {
    Fixture f = Valid();
    Word(f.post, 0x2200 + 0x0c, 0x12345678);
    Run(f);
    Check(f.observation.usable && f.observation.relation_read_valid &&
              f.observation.relation_nonzero &&
              f.observation.relation_stable &&
              f.observation.relation_usable &&
              f.insertion.relation_token == 0x12345678,
          "relation token is read as a big-endian u32 in both post passes");
  }
  {
    Fixture f = Valid();
    f.post_second = f.post;
    Word(f.post_second, 0x2200 + 0x0c, 0x87654321);
    f.unstable_post = true;
    Run(f);
    Check(f.observation.usable && f.observation.post_valid &&
              f.observation.relation_read_valid &&
              f.observation.relation_nonzero &&
              !f.observation.relation_stable &&
              !f.observation.relation_usable &&
              f.insertion.node == 0x2200,
          "relation-only pass instability does not change legacy usability");
  }
  {
    Fixture f = Valid();
    f.failed_addresses.insert(0x2200 + 0x0c);
    Run(f);
    Check(f.observation.usable && f.observation.post_valid &&
              !f.observation.relation_read_valid &&
              !f.observation.relation_nonzero &&
              !f.observation.relation_stable &&
              !f.observation.relation_usable &&
              f.insertion.node == 0x2200,
          "relation read failure leaves legacy insertion usable");
  }
  {
    Fixture f = Valid();
    Word(f.post, 0x2200 + 0x0c, 0);
    Run(f);
    Check(f.observation.usable && f.observation.relation_read_valid &&
              !f.observation.relation_nonzero &&
              f.observation.relation_stable &&
              !f.observation.relation_usable &&
              f.insertion.node == 0x2200 &&
              f.insertion.relation_token == 0,
          "zero relation token is stable but not relation-usable");
  }
}
void TestEmptyAndEveryInsertionPosition() {
  {
    Fixture f;
    List(f.pre, {});
    List(f.post, {{0x2200, 0x3200}});
    Word(f.post, 0x5000, 0x3200);
    Run(f);
    Check(f.observation.usable && f.observation.pre_count == 0 &&
              f.observation.post_count == 1 &&
              f.insertion.node == 0x2200,
          "empty registry to one member is an exact insertion");
  }
  for (const std::size_t position : {std::size_t{0}, std::size_t{1},
                                     std::size_t{2}}) {
    Fixture f;
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> before{
        {0x2000, 0x3000}, {0x2100, 0x3100}};
    auto after = before;
    after.insert(after.begin() + static_cast<std::ptrdiff_t>(position),
                 {0x2200, 0x3200});
    List(f.pre, before); List(f.post, after); Word(f.post, 0x5000, 0x3200);
    Run(f);
    Check(f.observation.usable && f.observation.exactly_one_new_pair &&
              f.observation.survivors_unchanged_ordered,
          "front, middle, and back insertion preserve survivor order");
  }
}
void TestContextAuthorityAndSkip() {
  Fixture f = Valid();
  Context initial{};
  for (std::size_t i = 0; i < initial.words.size(); ++i) initial.words[i] = i + 3;
  Context oracle = initial, wrapped = initial;
  std::array<std::uint8_t, 8> base{};
  f.expected_context = &oracle; f.expected_base = base.data();
  Original(&f, &oracle, base.data());
  f.after = false; f.original_calls = 0; f.expected_context = &wrapped;
  CaptureAroundOriginal(Ops(f), &wrapped, base.data(), 0x5000,
                        kCanonicalCallerLr, 0x100, 9);
  Check(f.original_calls == 1 && std::memcmp(&oracle, &wrapped, sizeof(oracle)) == 0 &&
            f.observation.request == RequestClass::Skip &&
            !f.observation.pre_valid && !f.observation.post_valid &&
            !f.observation.usable && f.insertion.node == 0 &&
            f.read_calls == 0,
        "skip path calls original once and preserves every context byte");

  Fixture inserting = Valid();
  Context insert_oracle = initial, insert_wrapped = initial;
  inserting.expected_context = &insert_oracle;
  inserting.expected_base = base.data();
  Original(&inserting, &insert_oracle, base.data());
  inserting.after = false;
  inserting.scan_number = 0;
  inserting.original_calls = 0;
  inserting.read_calls = 0;
  inserting.expected_context = &insert_wrapped;
  CaptureAroundOriginal(Ops(inserting), &insert_wrapped, base.data(), 0x5000,
                        kCanonicalCallerLr, 0x100000001ull, 9);
  Check(inserting.original_calls == 1 && inserting.observation.usable &&
            std::memcmp(&insert_oracle, &insert_wrapped,
                        sizeof(insert_oracle)) == 0,
        "insert path snapshots full-width r4 and preserves all context bytes");
}
void TestFailClosedDiffs() {
  {
    Fixture f = Valid();
    f.scripted_tuples = true;
    Run(f, kCanonicalCallerLr + 4);
    Check(f.observation.exactly_one_new_pair && !f.observation.usable &&
              f.insertion.node == 0 &&
              f.insertion.tuple_status ==
                  thps8::viewport_registry_generation_tuple_v67::ProducerTupleStatus::NotObserved &&
              f.tuple_read_calls == 0,
          "unknown full-width caller cannot sample or publish identity");
  }
  {
    Fixture f = Valid(); Word(f.post, 0x5000, 0x9999); Run(f);
    Check(f.observation.exactly_one_new_pair &&
              !f.observation.descriptor_owner_matches && !f.observation.usable,
          "descriptor-owner disagreement fails closed");
  }
  {
    Fixture f = Valid(); Run(f, kCanonicalCallerLr, 1, 0);
    Check(!f.observation.descriptor_read_valid &&
              !f.observation.descriptor_owner_matches &&
              !f.observation.usable && f.insertion.node == 0,
          "missing descriptor fails closed without exporting the pair");
  }
  {
    Fixture f = Valid();
    List(f.post, {{0x2100, 0x3100}, {0x2200, 0x3200}, {0x2000, 0x3000}});
    Word(f.post, 0x5000, 0x3200); Run(f);
    Check(!f.observation.survivors_unchanged_ordered && !f.observation.usable,
          "survivor reorder is unrelated mutation");
  }
  {
    Fixture f = Valid();
    List(f.post, {{0x2000, 0x3999}, {0x2200, 0x3200}, {0x2100, 0x3100}});
    Word(f.post, 0x5000, 0x3200); Run(f);
    Check(!f.observation.exactly_one_new_pair && !f.observation.usable,
          "survivor pair mutation fails exact diff");
  }
  {
    Fixture f = Valid();
    List(f.post, {{0x2000, 0x3000}, {0x2200, 0x3200}, {0x2300, 0x3300},
                  {0x2100, 0x3100}});
    Word(f.post, 0x5000, 0x3200); Run(f);
    Check(!f.observation.count_plus_one && !f.observation.exactly_one_new_pair &&
              !f.observation.usable,
          "multiple additions fail closed");
  }
}
void TestScanFaultsAndCapacity() {
  {
    Fixture f = Valid(); f.fail_read = true; Run(f);
    Check(f.observation.pre_fault == ScanFault::Read &&
              f.observation.post_fault == ScanFault::Read &&
              f.original_calls == 1 && !f.observation.usable,
          "read faults do not suppress retail");
  }
  {
    Fixture f = Valid(); Word(f.pre, kRegistryCountGlobal, 9); Run(f);
    Check(f.observation.pre_fault == ScanFault::Count && !f.observation.usable,
          "declared count mismatch fails closed");
  }
  {
    Fixture f = Valid(); Word(f.post, kRegistryCountGlobal, 9); Run(f);
    Check(f.observation.pre_valid &&
              f.observation.post_fault == ScanFault::Count &&
              !f.observation.usable && f.insertion.owner == 0,
          "post-scan fault withholds the private insertion");
  }
  {
    Fixture f = Valid(); Word(f.pre, 0x2100 + 0x24, 0x9999); Run(f);
    Check(f.observation.pre_fault == ScanFault::Topology && !f.observation.usable,
          "broken backlink fails topology");
  }
  {
    Fixture f = Valid(); Word(f.pre, 0x2100 + 0x20, 0x2000); Run(f);
    Check(f.observation.pre_fault == ScanFault::Cycle && !f.observation.usable,
          "duplicate-node cycle fails closed");
  }
  {
    Fixture f = Valid(); Word(f.pre, 0x2000 + 0x20, 0x2000); Run(f);
    Check(f.observation.pre_fault == ScanFault::Cycle && !f.observation.usable,
          "self-cycle fails closed");
  }
  {
    Fixture f = Valid(); Word(f.pre, 0x2100, 0x3000); Run(f);
    Check(f.observation.pre_fault == ScanFault::DuplicateOwner &&
              !f.observation.usable,
          "duplicate owner fails closed");
  }
  {
    Fixture f = Valid();
    List(f.pre_second, {{0x2100, 0x3100}, {0x2000, 0x3000}});
    f.unstable_pre = true;
    Run(f);
    Check(f.observation.pre_fault == ScanFault::Unstable &&
              !f.observation.pre_valid && !f.observation.usable,
          "inconsistent consecutive pre-scans are explicitly unstable");
  }
  {
    Fixture f = Valid();
    f.post_second = f.post;
    List(f.post_second,
         {{0x2200, 0x3200}, {0x2000, 0x3000}, {0x2100, 0x3100}});
    Word(f.post_second, 0x5000, 0x3200);
    f.unstable_post = true;
    Run(f);
    Check(f.observation.pre_valid &&
              f.observation.post_fault == ScanFault::Unstable &&
              !f.observation.post_valid && !f.observation.usable,
          "inconsistent consecutive post-scans are explicitly unstable");
  }
  {
    Fixture f;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pre, post;
    for (std::uint32_t i = 0; i < kCapacity - 1; ++i)
      pre.emplace_back(0x2000 + i * 0x40, 0x5000 + i * 0x40);
    post = pre; post.emplace_back(0x8000, 0x9000);
    List(f.pre, pre); List(f.post, post); Word(f.post, 0xa000, 0x9000);
    Run(f, kCanonicalCallerLr, 1, 0xa000);
    Check(f.observation.pre_valid && f.observation.post_valid &&
              f.observation.post_count == kCapacity && f.observation.usable,
          "fixed capacity accepts an exact insertion reaching 64 entries");
  }
  {
    Fixture f;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pre, post;
    for (std::uint32_t i = 0; i < kCapacity; ++i)
      pre.emplace_back(0x2000 + i * 0x40, 0x5000 + i * 0x40);
    post = pre; post.emplace_back(0x8000, 0x9000);
    List(f.pre, pre); List(f.post, post); Word(f.post, 0xa000, 0x9000);
    Run(f, kCanonicalCallerLr, 1, 0xa000);
    Check(f.observation.pre_valid && f.observation.post_fault == ScanFault::Capacity &&
              !f.observation.usable,
          "fixed 64-entry capacity rejects a 65th post node");
  }
}
void TestNullSinkStillCallsOriginal() {
  Fixture f = Valid();
  Context context{}; std::array<std::uint8_t, 8> base{};
  f.expected_context = &context; f.expected_base = base.data();
  auto ops = Ops(f); ops.sink = nullptr;
  CaptureAroundOriginal(ops, &context, base.data(), 0x5000,
                        kCanonicalCallerLr, 1, 1);
  Check(f.original_calls == 1 && f.sink_calls == 0,
        "missing sink never suppresses original");
}
} // namespace
int main() {
  TestClassificationAndExactSuccess();
  TestPrivateGenerationTupleDiagnostic();
  TestRelationSurvivorCoherenceIsIndependentOfLegacyUsability();
  TestRelationCaptureIsIndependentOfLegacyUsability();
  TestEmptyAndEveryInsertionPosition();
  TestContextAuthorityAndSkip();
  TestFailClosedDiffs();
  TestScanFaultsAndCapacity();
  TestNullSinkStillCallsOriginal();
  return 0;
}
