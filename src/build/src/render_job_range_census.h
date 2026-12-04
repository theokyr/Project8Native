#pragma once

// Value-only correlation of an observed allocation reservation, job publication,
// and CBC0's actual job POINTER load. This is not a 312-byte content read,
// allocator lifetime, payload overwrite, resource release, or GPU certificate.
#include "render_handoff_census.h"
#include <array>
#include <cstdint>
#include <type_traits>

namespace thps8::render_job_range {
using render_handoff::Allocator;
using render_handoff::Lease;
using render_handoff::MainOrigin;
constexpr std::uint32_t kMaxBuilds = 8192, kMaxWriters = 64, kMaxReads = 65536;
constexpr std::uint32_t kRequested = 312, kRounded = 320, kAlignment = 16;
enum class Op : unsigned { BuildEnter, AllocationBegin, Reserve, AllocationReturn, Publish, BuildFinish, Read };
struct ScopeKey {
  std::uint32_t writer = 0;
  std::uint64_t invocation = 0;
  bool operator==(const ScopeKey&) const = default;
};
struct Producer {
  ScopeKey key{};
  MainOrigin main{};
  std::uint32_t caller = 0, entry_sp = 0, manager = 0;
  bool valid = false;
  bool operator==(const Producer&) const = default;
};
struct Reservation {
  std::uint32_t allocator = 0, returned = 0, rounded = 0, oldcursor = 0;
  std::uint32_t newcursor = 0, slot_bytes = 0, total = 0;
};
struct ConsumerRef {
  ScopeKey key{};
  std::uint64_t serial = 0, list_adoption = 0, list_publication = 0;
  MainOrigin list_origin{};
  Lease held{};
  std::uint32_t head = 0, caller = 0, entry_sp = 0, ordinal = 0;
  bool current = false, list_known = false, list_current = false, entry_invalidated = false;
};
struct Event {
  Op op = Op::BuildEnter;
  std::uint64_t ticket = 0;
  Producer producer{};
  Reservation reservation{};
  std::uint32_t pointer = 0;
  ConsumerRef consumer{};
  bool valid = false, normal = false;
};
struct Record {
  std::uint32_t id = 0;
  Producer producer{};
  std::uint64_t enter_ticket = 0, begin_ticket = 0, reserve_ticket = 0;
  std::uint64_t return_ticket = 0, publish_ticket = 0, finish_ticket = 0;
  Reservation reservation{};
  std::uint32_t allocator = 0, returned = 0, published = 0;
  Lease begin_lease{}, reserved_lease{}, return_lease{}, publish_lease{};
  bool allocation_seen = false, reservation_seen = false, return_seen = false, publish_seen = false;
  bool finished = false, normal = false, invalidated = false, range_matches = false;
  bool lease_matches = false, overlap = false, allocation_failed = false, missing = false;
};
struct Counters {
  std::uint64_t builds = 0, allocation_begins = 0, reservations = 0, allocation_returns = 0;
  std::uint64_t publishes = 0, build_finishes = 0, reads = 0, matches = 0;
  std::uint64_t unknown = 0, mismatches = 0, missing = 0, overlaps = 0, failures = 0, capacity_loss = 0;
};
struct Result {
  Event event{};
  Record allocation{};
  Lease read_lease{};
  Counters counters{};
  std::uint32_t address_candidates = 0, candidate_count = 0;
  bool candidate_known = false, matched = false, consumer_held_matches = false;
  bool read_lease_matches = false, consumer_current = false, ambiguous = false;
  bool unknown = false, poisoned = false, closed = false;
};
struct CloseSummary {
  std::uint64_t ticket = 0;
  Counters counters{};
  std::uint32_t active_builds = 0;
  std::uint64_t active_writer_mask = 0;
  // Indexed by immutable writer ID minus one. Nonzero IDs identify producers
  // truncated by this observation boundary, not normal returns or last use.
  std::array<std::uint32_t, kMaxWriters> active_record_ids{};
  bool closed = false, poisoned = false;
};
struct Limits { std::uint32_t builds = kMaxBuilds, reads = kMaxReads; };
static_assert(std::is_trivially_copyable_v<Event>);
static_assert(std::is_trivially_copyable_v<Result>);

class Model {
 public:
  explicit Model(Limits limits = {}) noexcept : limits_(limits) {
    if (!limits.builds || limits.builds > kMaxBuilds || !limits.reads || limits.reads > kMaxReads) Poison();
  }
  bool Failed() const noexcept { return failed_; }
  bool Closed() const noexcept { return close_.closed; }
  void Poison() noexcept { failed_ = true; }
  const Counters& counters() const noexcept { return counters_; }
  CloseSummary close_summary() const noexcept {
    auto value = close_;
    value.poisoned = failed_;
    if (!value.closed) value.counters = counters_;
    return value;
  }
  // An explicit ordered capture boundary, not capacity recovery. Retain the
  // entire bounded table and exact unfinished-producer identities forever.
  // Adapter-owned consumer End receipts remain owed for every pre-close read.
  CloseSummary Close(std::uint64_t ticket) noexcept {
    if (failed_) return close_summary();
    if (close_.closed || !render_handoff::Serial(ticket) || ticket <= last_ticket_) {
      ++counters_.failures; Poison(); return close_summary();
    }
    last_ticket_ = ticket;
    close_.ticket = ticket; close_.counters = counters_; close_.closed = true;
    for (unsigned i = 0; i < kMaxWriters; ++i) {
      if (!writers_[i].active) continue;
      ++close_.active_builds; close_.active_writer_mask |= std::uint64_t(1) << i;
      close_.active_record_ids[i] = writers_[i].active;
    }
    return close_summary();
  }
  // Same serialized Journal claimant as the handoff ledger. Tickets are a
  // strictly increasing SUBSEQUENCE; unrelated handoff events remain between.
  // family is a copied family0 snapshot from that exact ordered model prefix.
  Result Observe(const Event& event, const Allocator& family) noexcept {
    Result result; result.event = event;
    if (failed_) return FinishResult(result);
    if (!render_handoff::Serial(event.ticket) || event.ticket <= last_ticket_) return Fatal(result);
    last_ticket_ = event.ticket;
    // In-flight records may have received later journal tickets before the
    // capture-side stop became visible. Keep their raw event but do not admit
    // new records, finish old producers, advance counters, or qualify reads.
    if (close_.closed) { result.unknown = true; return FinishResult(result); }
    if (event.op == Op::Read) return Read(result, family);
    const auto key = event.producer.key;
    if (!ValidKey(key)) return Fatal(result);
    auto& writer = writers_[key.writer - 1];
    if (event.op == Op::BuildEnter) {
      if (writer.active || key.invocation <= writer.invocation) return Fatal(result);
      if (ValidProducer(event.producer)) {
        const auto& origin = event.producer.main;
        if (writer.origin.thread && (writer.origin.thread != origin.thread || writer.origin.main != origin.main ||
            origin.iteration < writer.origin.iteration || origin.ticket < writer.origin.ticket)) return Fatal(result);
        for (unsigned i = 0; i < kMaxWriters; ++i)
          if (i != key.writer - 1 && writers_[i].origin.thread == origin.thread) return Fatal(result);
        writer.origin = origin;
      }
      if (counters_.builds == limits_.builds) { ++counters_.capacity_loss; return Fatal(result); }
      writer.invocation = key.invocation;
      writer.active = static_cast<std::uint32_t>(++counters_.builds);
      auto& record = records_[writer.active - 1];
      record.id = writer.active; record.producer = event.producer; record.enter_ticket = event.ticket;
      record.invalidated = !event.valid || !ValidProducer(event.producer);
      if (record.invalidated) ++counters_.unknown;
      result.allocation = record;
      return FinishResult(result);
    }
    if (!writer.active || writer.invocation != key.invocation) return Fatal(result);
    auto& record = records_[writer.active - 1];
    if (event.producer != record.producer) return Fatal(result);
    if (!event.valid) record.invalidated = true;
    switch (event.op) {
    case Op::AllocationBegin:
      if (record.allocation_seen || record.reservation_seen || record.return_seen || record.publish_seen) return Fatal(result);
      record.allocation_seen = true; record.begin_ticket = event.ticket; record.allocator = event.pointer;
      record.begin_lease = At(family, family.current_slot);
      record.lease_matches = record.begin_lease.known && record.begin_lease.allocator == record.allocator;
      if (!record.lease_matches) record.invalidated = true;
      ++counters_.allocation_begins;
      break;
    case Op::Reserve: {
      if (!record.allocation_seen || record.reservation_seen || record.return_seen || record.publish_seen) return Fatal(result);
      record.reservation_seen = true; record.reserve_ticket = event.ticket; record.reservation = event.reservation;
      const auto& r = record.reservation;
      record.reserved_lease = At(family, r.slot_bytes / 4);
      record.range_matches = RangeMatches(r) && r.allocator == record.allocator;
      record.lease_matches = record.lease_matches && !(r.slot_bytes % 4) &&
          record.reserved_lease.known && record.reserved_lease == record.begin_lease &&
          family.current_slot == r.slot_bytes / 4;
      if (!record.range_matches || !record.lease_matches) { record.invalidated = true; ++counters_.mismatches; }
      if (record.range_matches && record.reserved_lease.known) {
        for (std::uint32_t i = 0; i < counters_.builds; ++i) {
          auto& old = records_[i];
          if (old.id != record.id && old.reservation_seen && old.range_matches && old.reserved_lease == record.reserved_lease &&
              r.oldcursor < old.reservation.newcursor && old.reservation.oldcursor < r.newcursor) {
            old.overlap = old.invalidated = record.overlap = record.invalidated = true;
            ++counters_.overlaps;
          }
        }
      }
      ++counters_.reservations;
      break;
    }
    case Op::AllocationReturn:
      if (!record.allocation_seen || record.return_seen || record.publish_seen) return Fatal(result);
      record.return_seen = true; record.return_ticket = event.ticket; record.returned = event.pointer;
      record.allocation_failed = !event.pointer;
      record.return_lease = At(family, record.reserved_lease.slot);
      if (event.pointer) {
        if (!record.reservation_seen) Missing(record);
        if (event.pointer != record.reservation.returned || !record.range_matches) {
          record.invalidated = true; ++counters_.mismatches;
        }
        record.lease_matches = record.lease_matches && record.return_lease.known &&
            record.return_lease == record.reserved_lease;
        if (!record.lease_matches) record.invalidated = true;
      } else if (record.reservation_seen) { record.invalidated = true; ++counters_.mismatches; }
      ++counters_.allocation_returns;
      break;
    case Op::Publish:
      if (!record.return_seen || record.publish_seen) return Fatal(result);
      record.publish_seen = true; record.publish_ticket = event.ticket; record.published = event.pointer;
      record.publish_lease = At(family, record.reserved_lease.slot);
      record.lease_matches = record.lease_matches && record.publish_lease.known &&
          record.publish_lease == record.reserved_lease;
      if (!event.pointer || event.pointer != record.returned || record.allocation_failed || !record.lease_matches) {
        record.invalidated = true; ++counters_.mismatches;
      }
      ++counters_.publishes;
      break;
    case Op::BuildFinish:
      record.finished = true; record.normal = event.normal; record.finish_ticket = event.ticket;
      if (!event.normal) record.invalidated = true;
      if (record.allocation_seen && (!record.return_seen || (!record.allocation_failed && !record.publish_seen))) Missing(record);
      writer.active = 0; ++counters_.build_finishes;
      break;
    default: return Fatal(result);
    }
    result.allocation = record;
    return FinishResult(result);
  }

 private:
  struct Writer { std::uint64_t invocation = 0; std::uint32_t active = 0; MainOrigin origin{}; };
  struct Reader { ConsumerRef identity{}; std::uint64_t serial_highwater = 0; bool seen = false; };
  static bool ValidKey(ScopeKey key) noexcept {
    return key.writer && key.writer <= kMaxWriters && key.invocation && key.invocation <= 65536;
  }
  static bool ValidProducer(const Producer& p) noexcept {
    return p.valid && render_handoff::Valid(p.main) && p.manager == 0x827EB030 &&
        (p.caller == 0x8232A594 || p.caller == 0x8232A638 || p.caller == 0x8232A700) &&
        p.entry_sp >= 272 && render_handoff::Range(p.entry_sp, 4, 16);
  }
  static Lease At(const Allocator& a, std::uint32_t slot) noexcept {
    Lease result{a.address, slot, a.slot_count, a.binding, slot < render_handoff::kMaxSlots ? a.generations[slot] : 0, false};
    result.known = a.bound && render_handoff::Range(a.address, 360, 4) && render_handoff::Serial(a.binding) &&
        a.slot_count && a.slot_count <= render_handoff::kMaxSlots && a.current_slot < a.slot_count && slot < a.slot_count &&
        result.generation <= render_handoff::kSerialLimit;
    return result;
  }
  static bool RangeMatches(const Reservation& r) noexcept {
    // FC340 rounds up to16, then skips a 32-byte-aligned result. Thus the
    // returned address is congruent to16 mod32, not merely aligned to16.
    const std::uint64_t rounded = (std::uint64_t(r.oldcursor) + 15) & ~std::uint64_t(15);
    const auto returned = rounded + ((rounded & 31) == 0 ? 16 : 0);
    const auto end = returned + kRounded;
    return r.oldcursor && returned <= UINT32_MAX && end <= UINT32_MAX &&
        r.returned == returned && r.rounded == kRounded && r.newcursor == end &&
        r.total == end - r.oldcursor && !(r.slot_bytes % 4) && r.slot_bytes / 4 < render_handoff::kMaxSlots;
  }
  static bool SameReader(const ConsumerRef& a, const ConsumerRef& b) noexcept {
    return a.key == b.key && a.serial == b.serial && a.list_adoption == b.list_adoption &&
        a.list_publication == b.list_publication && a.list_origin == b.list_origin && a.held == b.held &&
        a.head == b.head && a.caller == b.caller && a.entry_sp == b.entry_sp &&
        a.list_known == b.list_known && a.entry_invalidated == b.entry_invalidated;
  }
  Result Read(Result result, const Allocator& family) noexcept {
    const auto& event = result.event; const auto& c = event.consumer;
    if (!ValidKey(c.key) || !c.ordinal || c.ordinal > kMaxReads) return Fatal(result);
    auto& reader = readers_[c.key.writer - 1];
    if (!reader.seen || c.key.invocation > reader.identity.key.invocation) {
      if (c.ordinal != 1 || (reader.seen && c.serial && c.serial <= reader.serial_highwater)) return Fatal(result);
    } else if (!SameReader(c, reader.identity) || c.ordinal != reader.identity.ordinal + 1) return Fatal(result);
    if (counters_.reads == limits_.reads) { ++counters_.capacity_loss; return Fatal(result); }
    reader.seen = true; reader.identity = c;
    if (c.serial) reader.serial_highwater = c.serial;
    ++counters_.reads;
    result.consumer_current = event.valid && c.current && c.list_current && c.list_known &&
        render_handoff::Serial(c.serial) && render_handoff::Serial(c.list_adoption) &&
        render_handoff::Serial(c.list_publication) && render_handoff::Valid(c.list_origin) &&
        c.caller == 0x8234EA1C && c.entry_sp > 336 && render_handoff::Range(c.entry_sp, 4, 16);
    for (std::uint32_t i = 0; i < counters_.builds; ++i) {
      const auto& record = records_[i];
      if (!record.publish_seen || !event.pointer || record.published != event.pointer) continue;
      ++result.address_candidates;
      if (!c.held.known || !record.reserved_lease.known || c.held != record.reserved_lease) continue;
      ++result.candidate_count;
      result.allocation = record;
    }
    result.ambiguous = result.candidate_count > 1;
    result.candidate_known = result.candidate_count == 1;
    if (!result.candidate_known) result.allocation = {};
    result.read_lease = At(family, c.held.slot);
    // Unknown original held slots are placeholders, even when numeric slot0
    // happens to be readable in the current family.
    if (!c.held.known) result.read_lease.known = false;
    result.consumer_held_matches = result.candidate_known && c.held == result.allocation.reserved_lease;
    result.read_lease_matches = c.held.known && result.read_lease.known && result.read_lease == c.held;
    const auto& record = result.allocation;
    // This is family0 range/list provenance only. The retained canonical entry
    // invalidity can arise from a different family or snapshot channel and is
    // not reinterpreted as whole-consumer validity or completion authority.
    result.matched = result.candidate_known && result.consumer_current && result.read_lease_matches &&
        record.finished && record.normal && !record.invalidated && record.range_matches && record.lease_matches &&
        !record.overlap && record.reservation_seen && record.return_seen && record.publish_seen;
    result.unknown = !result.matched;
    if (result.matched) ++counters_.matches;
    else ++counters_.unknown;
    return FinishResult(result);
  }
  void Missing(Record& record) noexcept {
    if (!record.missing) { record.missing = true; ++counters_.missing; }
    record.invalidated = true;
  }
  Result FinishResult(Result result) const noexcept {
    result.counters = counters_; result.poisoned = failed_; result.closed = close_.closed;
    return result;
  }
  Result Fatal(Result result) noexcept { ++counters_.failures; Poison(); return FinishResult(result); }
  Limits limits_{};
  std::array<Record, kMaxBuilds> records_{};
  std::array<Writer, kMaxWriters> writers_{};
  std::array<Reader, kMaxWriters> readers_{};
  Counters counters_{};
  CloseSummary close_{};
  std::uint64_t last_ticket_ = 0;
  bool failed_ = false;
};
} // namespace thps8::render_job_range
