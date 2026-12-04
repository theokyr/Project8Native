#pragma once
// Authored value-only source-seam ledger. Numeric guest addresses and observer
// tokens are not guest lifetimes, allocation extents, payload or replay proof.
#include "main_owner_callback_census.h"
#include <array>
#include <cstdint>

namespace thps8::main_owner_message {
namespace owner = main_owner_callback;
using Controls = owner::Controls;
inline constexpr std::uint32_t kRecordLimit = 128, kDispatchLimit = 32, kHandlerLimit = 64;
inline constexpr std::uint32_t kNestedDepthLimit = 4;
inline constexpr std::uint32_t kCandidateLimit = 128;
struct ChildCertificate {
  owner::SelectionCertificate selection{};
  owner::Token callback_token{};
  std::uint32_t child_ordinal = 0, owner = 0, child = 0, entry_sp = 0;
  bool current = false;
};
inline bool Valid(const ChildCertificate& c) noexcept {
  return c.current && owner::Valid(c.selection) && c.selection.selected.callback == owner::kDispatch &&
      task_dispatch::Serial(c.callback_token.generation) && c.child_ordinal && c.child_ordinal <= owner::kChildLimit &&
      task_dispatch::Range(c.owner, 7680) && task_dispatch::Range(c.child, 4464) &&
      c.selection.origin.entry_sp > 464 && c.entry_sp == c.selection.origin.entry_sp - 352;
}
inline bool Same(const ChildCertificate& a, const ChildCertificate& b) noexcept {
  return owner::SameSelection(a.selection, b.selection) && a.callback_token == b.callback_token &&
      a.child_ordinal == b.child_ordinal && a.owner == b.owner && a.child == b.child && a.entry_sp == b.entry_sp;
}
inline bool After(const ChildCertificate& a, const ChildCertificate& b) noexcept {
  if (a.callback_token == b.callback_token)
    return owner::SameSelection(a.selection, b.selection) && a.child_ordinal > b.child_ordinal;
  return a.callback_token.generation > b.callback_token.generation && owner::After(a.selection, b.selection);
}
struct Token {
  std::uint64_t generation = 0;
  explicit operator bool() const noexcept { return generation != 0; }
  bool operator==(const Token&) const = default;
};
struct DispatchToken {
  Token scope{}; std::uint32_t ordinal = 0;
  explicit operator bool() const noexcept { return bool(scope) && ordinal; }
  bool operator==(const DispatchToken&) const = default;
};
struct HandlerToken {
  DispatchToken dispatch{}; std::uint32_t ordinal = 0;
  explicit operator bool() const noexcept { return bool(dispatch) && ordinal; }
  bool operator==(const HandlerToken&) const = default;
};
struct CandidateToken {
  DispatchToken dispatch{}; std::uint32_t ordinal = 0;
  explicit operator bool() const noexcept { return bool(dispatch) && ordinal; }
  bool operator==(const CandidateToken&) const = default;
};
struct BodySeam { std::uint32_t sp = 0, child = 0; Controls controls{}; };
struct CopyArguments {
  std::uint32_t destination = 0, source = 0, size = 0, size_register = 0;
};
struct CopyReturn {
  std::uint32_t lr = 0, reset_peer = 0, size_register = 0;
};
struct PeerEvent {
  bool selected = false, prepared = false, returned = false, reset = false, advanced = false;
  std::uint32_t peer = 0, reset_peer = 0, stored_peer = 0, reset_base = 0, new_cursor = 0,
                advance_size = 0, return_size = 0, return_lr = 0, copy_target = 0;
  CopyArguments arguments{};
  Controls selected_controls{}, prepared_controls{}, returned_controls{}, reset_controls{}, advance_controls{};
  bool positive_size = false, size_matches = false, branch_matches = false,
       peer_matches = false, reset_matches = false, cursor_matches = false;
  bool CompleteCopy() const noexcept { return prepared && returned && reset && advanced; }
};
struct MessageSnapshot {
  std::uint32_t address = 0, type = 0, size = 0, owner = 0, child = 0, flags = 0, userdata = 0;
  bool readable = false;
};
struct DispatchEntry {
  std::uint32_t caller = 0, sp = 0, owner_table = 0, child_register = 0, saved_r31 = 0;
  MessageSnapshot message{};
  Controls controls{};
};
struct DispatchReturn {
  std::uint32_t lr = 0, sp = 0, child_register = 0, saved_r31 = 0, result = 0;
  bool normal = false;
  Controls controls{};
};
// V319 register-only evidence. These contain no checked message/handler
// metadata and cannot establish readability, loaded-slot or admission equality.
struct RegisterDispatchEntry {
  std::uint32_t caller = 0, sp = 0, owner_table = 0, child_register = 0,
                saved_r31 = 0, message = 0;
  Controls controls{};
};
struct RegisterHandlerInput {
  std::uint32_t sp = 0, argument = 0, message_register = 0, handler = 0,
                target = 0, next = 0;
  Controls controls{};
};
// Actual materialized registers after the mask load and userdata store. These
// are numeric source seams, not checked metadata or receiver lifetime proofs.
struct RegisterPredicateInput {
  std::uint32_t sp = 0, mask = 0, flags = 0, handler = 0, message = 0, next = 0;
  Controls controls{};
};
struct RegisterUserdataInput {
  std::uint32_t sp = 0, userdata = 0, handler = 0, message = 0, next = 0;
  Controls controls{};
};
struct CandidateEvent {
  CandidateToken token{};
  RegisterPredicateInput before{};
  RegisterUserdataInput userdata{};
  std::uint32_t handler_ordinal = 0;
  bool admitted = false, userdata_seen = false, closed = false;
};
// Exact82238208 parent-handler route only. r28 is the parent's message, not
// a child register or checked message metadata. No borrowed guest pointers.
struct RegisterNestedDispatchEntry {
  std::uint32_t caller = 0, sp = 0, owner_table = 0, parent_message = 0,
                saved_r31 = 0, message = 0;
  Controls controls{};
};
struct NestedDispatchReturn {
  std::uint32_t lr = 0, sp = 0, parent_message = 0, saved_r31 = 0, result = 0;
  bool normal = false;
  Controls controls{};
};
struct HandlerSnapshot {
  std::uint32_t address = 0, loaded_target = 0, userdata = 0, admission_mask = 0;
  bool readable = false;
};
struct HandlerInput {
  std::uint32_t sp = 0, argument = 0, message_register = 0, target = 0, next = 0;
  MessageSnapshot message{};
  HandlerSnapshot handler{};
  Controls controls{};
};
struct HandlerReturn {
  std::uint32_t sp = 0, lr = 0, message_register = 0, next = 0, result = 0;
  bool normal = false;
  Controls controls{};
};
struct DispatchEvent {
  DispatchToken token{};
  DispatchEntry entry{};
  DispatchReturn after{};
  RegisterDispatchEntry register_entry{};
  DispatchToken parent_dispatch{};
  HandlerToken parent_handler{};
  RegisterNestedDispatchEntry nested_entry{};
  NestedDispatchReturn nested_after{};
  std::uint32_t depth = 0;
  std::uint32_t handlers = 0, returns = 0;
  std::uint32_t candidates = 0, last_candidate = 0;
  bool finished = false, register_only = false;
};
struct HandlerEvent {
  HandlerToken token{};
  HandlerInput before{};
  HandlerReturn after{};
  RegisterHandlerInput register_before{};
  std::uint32_t nested_dispatch_ordinal = 0;
  std::uint32_t candidate_ordinal = 0;
  bool finished = false, target_matches = false, userdata_matches = false,
       admission_matches = false, message_matches = false, register_only = false;
};
struct Record {
  ChildCertificate parent{};
  Token token{};
  std::uint64_t invocation = 0, publication = 0;
  Controls entry_controls{}, return_controls{};
  std::array<PeerEvent, 2> peers{};
  std::array<DispatchEvent, kDispatchLimit> dispatches{};
  std::array<HandlerEvent, kHandlerLimit> handlers{};
  std::array<CandidateEvent, kCandidateLimit> candidates{};
  DispatchToken pending_dispatch{};
  HandlerToken pending_handler{};
  CandidateToken pending_candidate{};
  std::uint32_t dispatch_stored = 0, handler_stored = 0, result = 0;
  std::uint32_t candidate_stored = 0;
  std::uint32_t max_dispatch_depth = 0;
  std::uint64_t selected_peers = 0, prepared_copies = 0, copy_returns = 0,
                resets = 0, advances = 0, dispatch_entries = 0, dispatch_returns = 0,
                dispatch_unwinds = 0, handler_entries = 0, handler_returns = 0,
                handler_unwinds = 0, missing = 0, lost = 0, nested = 0,
                unreadable = 0, identity_loss = 0, raw_mismatches = 0;
  std::uint64_t nested_dispatches = 0;
  std::uint64_t candidate_entries = 0, candidate_admitted = 0, candidate_rejected = 0,
                candidate_closed = 0, userdata_stores = 0, candidate_linked = 0, candidate_lost = 0;
  bool predicate_coverage = false;
  bool active = false, normal_return = false, invalidated = false, saturated = false;
  // Integration declares which physical seams it enables. The initial V318
  // runtime is peer-only (handler_coverage=0); empty dispatcher/handler arrays
  // must not be interpreted as observed absence of messages or handlers.
  bool CompleteObservation() const noexcept {
    if (!token || active || !normal_return || invalidated || saturated || pending_dispatch || pending_handler || pending_candidate ||
        missing || lost || dispatch_unwinds || handler_unwinds || dispatch_entries != dispatch_returns ||
        dispatch_entries != dispatch_stored || handler_entries != handler_returns || handler_entries != handler_stored)
      return false;
    if (predicate_coverage && (candidate_entries != candidate_stored || candidate_lost ||
        candidate_closed != candidate_stored || candidate_admitted != userdata_stores ||
        candidate_admitted != candidate_linked || candidate_linked != handler_stored)) return false;
    for (const auto& p : peers) if (p.prepared && !p.CompleteCopy()) return false;
    return true;
  }
  // Raw mismatch is separate from instrumentation/lifecycle completeness.
  bool RawMatches() const noexcept { return raw_mismatches == 0; }
};
struct Counters {
  std::uint64_t entries = 0, reserved = 0, skipped = 0, suppressed = 0,
                rejected = 0, normal = 0, unwind = 0, errors = 0;
  bool saturated = false;
};
struct Limits {
  std::uint32_t records = kRecordLimit, dispatches = kDispatchLimit, handlers = kHandlerLimit;
  std::uint64_t generations = UINT64_MAX - 1;
  std::uint32_t candidates = kCandidateLimit;
};

class Census {
 public:
  explicit Census(Limits limits = {}) noexcept : limits_(limits) {
    poisoned_ = !limits.records || limits.records > kRecordLimit || !limits.dispatches ||
        limits.dispatches > kDispatchLimit || !limits.handlers || limits.handlers > kHandlerLimit ||
        !limits.candidates || limits.candidates > kCandidateLimit ||
        !task_dispatch::Serial(limits.generations);
  }
  const Record& record() const noexcept { return record_; }
  const Counters& counters() const noexcept { return counters_; }
  bool poisoned() const noexcept { return poisoned_; }
  Token Begin(const ChildCertificate& c, Controls fp, std::uint32_t stride = 1,
              bool predicate_coverage = false) noexcept {
    Count(counters_.entries);
    if (record_.active) { Count(record_.nested); Fail(); return {}; }
    if (poisoned_ || !Valid(c) || !stride || stride > 1024 || (have_previous_ && !After(c, previous_))) {
      Count(counters_.rejected); return {};
    }
    previous_ = c; have_previous_ = true;
    if (counters_.entries > 8 && counters_.entries % stride) { Count(counters_.skipped); return {}; }
    if (counters_.reserved >= limits_.records) { Count(counters_.suppressed); return {}; }
    if (generation_ >= limits_.generations) { poisoned_ = true; Count(counters_.errors); return {}; }
    record_ = {}; record_.parent = c; record_.token = {++generation_}; record_.active = true;
    record_.entry_controls = fp; record_.invocation = counters_.entries;
    record_.predicate_coverage = predicate_coverage;
    Count(counters_.reserved); record_.publication = counters_.reserved;
    return record_.token;
  }
  // Physical peer selections AFTER82233F4C / AFTER82233FA0. Selected-only is
  // legal: null peer0 bypasses peer1; a nonpositive size does not call a copier.
  bool PeerSelected(Token t, std::uint32_t path, BodySeam at, std::uint32_t peer) noexcept {
    if (!Body(t, path, at) || record_.dispatch_entries) return Reject();
    auto& p = record_.peers[path];
    if (p.selected || (path == 0 && record_.peers[1].selected) ||
        (path == 1 && (!record_.peers[0].selected ||
          (record_.peers[0].prepared && !record_.peers[0].CompleteCopy())))) return Reject();
    p.selected = true; p.peer = peer; p.selected_controls = at.controls; Count(record_.selected_peers);
    if (path == 1) Raw(record_.peers[0].peer != 0);
    return true;
  }
  // AFTER82233F74 / AFTER82233FC8, before the direct small/large-copy choice.
  bool CopyPrepared(Token t, std::uint32_t path, BodySeam at, CopyArguments args) noexcept {
    if (!Body(t, path, at) || record_.dispatch_entries) return Reject();
    auto& p = record_.peers[path];
    if (!p.selected || p.prepared || (path == 0 && record_.peers[1].selected)) return Reject();
    p.prepared = true; p.arguments = args; p.prepared_controls = at.controls;
    p.positive_size = args.size && args.size < 0x80000000u;
    p.size_matches = args.size == args.size_register;
    Raw(p.peer != 0); Raw(p.positive_size); Raw(p.size_matches);
    Count(record_.prepared_copies); return true;
  }
  // AFTER rejoin loads82233F88 /82233FDC: each is reachable only after a
  // direct copier's literal return. The actual inherited LR identifies it.
  bool CopyReturned(Token t, std::uint32_t path, BodySeam at, CopyReturn value) noexcept {
    if (!Body(t, path, at)) return Reject();
    auto& p = record_.peers[path];
    if (!p.prepared || p.returned) return Reject();
    p.returned = true; p.return_lr = value.lr; p.reset_peer = value.reset_peer;
    p.return_size = value.size_register;
    p.returned_controls = at.controls; Count(record_.copy_returns);
    const auto small_lr = path == 0 ? 0x82233F88u : 0x82233FDCu;
    const auto large_lr = path == 0 ? 0x82233F80u : 0x82233FD4u;
    if (value.lr != small_lr && value.lr != large_lr) { Count(record_.identity_loss); return Reject(); }
    p.copy_target = value.lr == small_lr ? 0x8262C2B0 : 0x823A8C98;
    p.branch_matches = (value.lr == large_lr) == (p.arguments.size > 256);
    p.peer_matches = p.peer == value.reset_peer;
    Raw(p.branch_matches); Raw(p.peer_matches); Raw(value.size_register == p.arguments.size);
    return true;
  }
  // AFTER actual stores82233F90 /82233FE4, not a scratch/read witness.
  bool ResetStored(Token t, std::uint32_t path, BodySeam at,
                   std::uint32_t peer, std::uint32_t base) noexcept {
    if (!Body(t, path, at)) return Reject();
    auto& p = record_.peers[path];
    if (!p.returned || p.reset) return Reject();
    p.reset = true; p.stored_peer = peer; p.reset_base = base; p.reset_controls = at.controls;
    p.reset_matches = peer == p.reset_peer && base == p.arguments.source;
    Raw(p.reset_matches); Count(record_.resets); return true;
  }
  // AFTER actual current-child cursor stores82233F9C /82233FF0.
  bool AdvanceStored(Token t, std::uint32_t path, BodySeam at,
                     std::uint32_t cursor, std::uint32_t size) noexcept {
    if (!Body(t, path, at)) return Reject();
    auto& p = record_.peers[path];
    if (!p.reset || p.advanced) return Reject();
    p.advanced = true; p.new_cursor = cursor; p.advance_size = size; p.advance_controls = at.controls;
    p.cursor_matches = cursor == std::uint32_t(p.arguments.destination + p.arguments.size) && size == p.arguments.size;
    Raw(p.cursor_matches); Count(record_.advances); return true;
  }
  DispatchToken BeginDispatch(Token t, DispatchEntry entry) noexcept {
    if (!Match(t)) return {};
    Count(record_.dispatch_entries);
    if (record_.pending_dispatch || record_.pending_handler) { Count(record_.nested); Reject(); return {}; }
    for (const auto& p : record_.peers) if (p.prepared && !p.CompleteCopy()) { Reject(); return {}; }
    if (!DispatchGeometry(entry)) { Count(record_.identity_loss); Reject(); return {}; }
    if (record_.dispatch_stored >= limits_.dispatches) { Count(record_.lost); Reject(); return {}; }
    auto& event = record_.dispatches[record_.dispatch_stored++];
    event.token = {t, record_.dispatch_stored}; event.entry = entry;
    record_.pending_dispatch = event.token;
    Readable(entry.message.readable);
    Raw(entry.message.type <= 255); Raw(entry.message.owner == record_.parent.owner);
    Raw(entry.message.child == record_.parent.child);
    return event.token;
  }
  // The route certificate is numeric stack/register geometry only. No
  // message/handler memory is read or represented as a readable snapshot.
  DispatchToken BeginRegisterDispatch(Token t, RegisterDispatchEntry entry) noexcept {
    if (!Match(t)) return {};
    Count(record_.dispatch_entries);
    if (record_.pending_dispatch || record_.pending_handler) { Count(record_.nested); Reject(); return {}; }
    for (const auto& p : record_.peers) if (p.prepared && !p.CompleteCopy()) { Reject(); return {}; }
    if (!RegisterDispatchGeometry(entry)) { Count(record_.identity_loss); Reject(); return {}; }
    if (record_.dispatch_stored >= limits_.dispatches) { Count(record_.lost); Reject(); return {}; }
    auto& event = record_.dispatches[record_.dispatch_stored++];
    event.token = {t, record_.dispatch_stored}; event.register_only = true;
    event.register_entry = entry; record_.pending_dispatch = event.token;
    return event.token;
  }
  DispatchToken BeginNestedRegisterDispatch(HandlerToken parent, RegisterNestedDispatchEntry entry) noexcept {
    if (!Match(parent.dispatch.scope)) return {};
    Count(record_.dispatch_entries);
    if (!parent || parent != record_.pending_handler || parent.dispatch != record_.pending_dispatch ||
        parent.ordinal > record_.handler_stored || parent.dispatch.ordinal > record_.dispatch_stored) {
      Count(record_.nested); Count(record_.identity_loss); Reject(); return {};
    }
    auto& handler = record_.handlers[parent.ordinal - 1];
    const auto& outer = record_.dispatches[parent.dispatch.ordinal - 1];
    if (!handler.register_only || !outer.register_only || handler.finished || outer.finished ||
        handler.token != parent || handler.nested_dispatch_ordinal ||
        handler.register_before.target != 0x82238208 ||
        handler.register_before.sp <= 704 + 128 || entry.caller != 0x822383C4 ||
        entry.sp != handler.register_before.sp - 704 || entry.message != entry.sp + 96 ||
        entry.parent_message != handler.register_before.argument ||
        entry.owner_table != record_.parent.owner + 12 || entry.saved_r31 != 0x82970000) {
      Count(record_.nested); Count(record_.identity_loss); Reject(); return {};
    }
    if (outer.depth >= kNestedDepthLimit || record_.dispatch_stored >= limits_.dispatches) {
      Count(record_.nested); Count(record_.lost); Reject(); return {};
    }
    auto& event = record_.dispatches[record_.dispatch_stored++];
    event.token = {parent.dispatch.scope, record_.dispatch_stored}; event.register_only = true;
    event.parent_dispatch = parent.dispatch; event.parent_handler = parent;
    event.depth = outer.depth + 1; event.nested_entry = entry;
    handler.nested_dispatch_ordinal = event.token.ordinal;
    record_.pending_dispatch = event.token; record_.pending_handler = {};
    Count(record_.nested_dispatches);
    if (event.depth > record_.max_dispatch_depth) record_.max_dispatch_depth = event.depth;
    return event.token;
  }
  CandidateToken Predicate(DispatchToken token, RegisterPredicateInput value) noexcept {
    if (!DispatchMatch(token)) return {};
    Count(record_.candidate_entries);
    auto& dispatch = record_.dispatches[token.ordinal - 1];
    if (!record_.predicate_coverage || !dispatch.register_only || record_.pending_handler) {
      Count(record_.nested); Reject(); return {};
    }
    const auto sp = dispatch.depth ? dispatch.nested_entry.sp : dispatch.register_entry.sp;
    const auto message = dispatch.depth ? dispatch.nested_entry.message : dispatch.register_entry.message;
    const bool geometry = value.sp == sp - 128;
    RetireCandidate(geometry); // A failed-frame hook cannot close the prior skip.
    if (record_.candidate_stored >= limits_.candidates) {
      Count(record_.candidate_lost); Count(record_.lost); Reject(); return {};
    }
    const auto previous = dispatch.last_candidate;
    auto& event = record_.candidates[record_.candidate_stored++];
    event.token = {token, record_.candidate_stored}; event.before = value;
    event.admitted = (value.mask & value.flags) == value.flags;
    Count(event.admitted ? record_.candidate_admitted : record_.candidate_rejected);
    ++dispatch.candidates; dispatch.last_candidate = event.token.ordinal;
    record_.pending_candidate = event.token;
    Raw(value.message == message);
    if (previous) {
      const auto& prior = record_.candidates[previous - 1];
      Raw(prior.before.next != 0 && value.handler == prior.before.next);
      if (prior.handler_ordinal) {
        const auto& handler = record_.handlers[prior.handler_ordinal - 1];
        Raw(handler.finished && handler.after.normal && !Stops(handler.after.result));
      }
    }
    if (!geometry) { Count(record_.identity_loss); RetireCandidate(false); Reject(); return {}; }
    return event.token;
  }
  bool UserdataStored(DispatchToken token, RegisterUserdataInput value) noexcept {
    if (!DispatchMatch(token)) return false;
    const auto candidate = record_.pending_candidate;
    if (!record_.predicate_coverage || !candidate || candidate.dispatch != token ||
        candidate.ordinal > record_.candidate_stored || record_.pending_handler) return Reject();
    auto& event = record_.candidates[candidate.ordinal - 1];
    if (event.userdata_seen || event.closed) { RetireCandidate(false); return Reject(); }
    event.userdata_seen = true; event.userdata = value; Count(record_.userdata_stores);
    Raw(event.admitted);
    Raw(value.handler == event.before.handler && value.message == event.before.message && value.next == event.before.next);
    if (value.sp != event.before.sp) { Count(record_.identity_loss); RetireCandidate(false); return Reject(); }
    return true;
  }
  HandlerToken SelectRegisterHandler(DispatchToken token, RegisterHandlerInput value) noexcept {
    if (!DispatchMatch(token)) return {};
    auto& dispatch = record_.dispatches[token.ordinal - 1];
    if (!dispatch.register_only) { Reject(); return {}; }
    Count(record_.handler_entries);
    if (record_.pending_handler) { Count(record_.nested); Reject(); return {}; }
    const auto sp = dispatch.depth ? dispatch.nested_entry.sp : dispatch.register_entry.sp;
    const auto message = dispatch.depth ? dispatch.nested_entry.message : dispatch.register_entry.message;
    if (value.sp != sp - 128) { Count(record_.identity_loss); RetireCandidate(false); Reject(); return {}; }
    if (record_.handler_stored >= limits_.handlers) { Count(record_.lost); RetireCandidate(false); Reject(); return {}; }
    const auto candidate = record_.pending_candidate;
    if (record_.predicate_coverage && (!candidate || candidate.dispatch != token ||
        candidate.ordinal > record_.candidate_stored || !record_.candidates[candidate.ordinal - 1].userdata_seen)) {
      RetireCandidate(false); Reject(); return {};
    }
    auto& event = record_.handlers[record_.handler_stored++];
    event.token = {token, record_.handler_stored}; event.register_only = true;
    event.register_before = value; record_.pending_handler = event.token; ++dispatch.handlers;
    event.message_matches = value.argument == message &&
        value.message_register == value.argument;
    Raw(event.message_matches);
    if (record_.predicate_coverage) {
      auto& predicate = record_.candidates[candidate.ordinal - 1];
      event.candidate_ordinal = candidate.ordinal; predicate.handler_ordinal = event.token.ordinal;
      Raw(predicate.admitted);
      Raw(value.handler == predicate.userdata.handler && value.message_register == predicate.userdata.message &&
          value.next == predicate.userdata.next);
      predicate.closed = true; Count(record_.candidate_closed); Count(record_.candidate_linked);
      record_.pending_candidate = {};
    }
    return event.token;
  }
  // AFTER82238194 (mtctr r11), immediately before actual bctrl82238198.
  HandlerToken SelectHandler(DispatchToken token, HandlerInput value) noexcept {
    if (!DispatchMatch(token)) return {};
    if (record_.dispatches[token.ordinal - 1].register_only) { Reject(); return {}; }
    Count(record_.handler_entries);
    if (record_.pending_handler) { Count(record_.nested); Reject(); return {}; }
    auto& dispatch = record_.dispatches[token.ordinal - 1];
    if (value.sp != dispatch.entry.sp - 128) { Count(record_.identity_loss); Reject(); return {}; }
    if (record_.handler_stored >= limits_.handlers) { Count(record_.lost); Reject(); return {}; }
    auto& event = record_.handlers[record_.handler_stored++];
    event.token = {token, record_.handler_stored}; event.before = value;
    record_.pending_handler = event.token; ++dispatch.handlers;
    Readable(value.message.readable && value.handler.readable && task_dispatch::Range(value.handler.address, 32));
    event.target_matches = value.target == value.handler.loaded_target;
    event.userdata_matches = value.message.userdata == value.handler.userdata;
    event.admission_matches = (value.handler.admission_mask & value.message.flags) == value.message.flags;
    event.message_matches = value.argument == dispatch.entry.message.address && value.message_register == value.argument &&
        value.message.address == value.argument && value.message.owner == record_.parent.owner &&
        value.message.child == record_.parent.child && value.message.type <= 255;
    Raw(event.target_matches); Raw(event.userdata_matches); Raw(event.admission_matches); Raw(event.message_matches);
    return event.token;
  }
  // AFTER82238198, before result branches. No handler/message/peer rereads.
  // A rejected physical seam must retire its pending borrow before another
  // call can occur. This is missing evidence, not a fabricated unwind/return.
  bool AbandonHandler(HandlerToken token) noexcept {
    if (!DispatchMatch(token.dispatch)) return false;
    if (!token || token != record_.pending_handler || token.ordinal > record_.handler_stored) return Reject();
    record_.pending_handler = {}; Count(record_.missing); record_.invalidated = true;
    return true;
  }
  bool AbandonDispatch(DispatchToken token) noexcept {
    if (!DispatchMatch(token)) return false;
    RetireCandidate(false);
    if (record_.pending_handler) { record_.pending_handler = {}; Count(record_.missing); }
    Count(record_.missing); record_.invalidated = true;
    return RestoreParent(record_.dispatches[token.ordinal - 1]);
  }
  bool ReturnHandler(HandlerToken token, HandlerReturn value) noexcept {
    if (!DispatchMatch(token.dispatch)) return false;
    if (!token || token != record_.pending_handler || token.ordinal > record_.handler_stored) return Reject();
    auto& event = record_.handlers[token.ordinal - 1];
    event.after = value; event.finished = true; record_.pending_handler = {};
    if (value.normal) {
      Count(record_.handler_returns); ++record_.dispatches[token.dispatch.ordinal - 1].returns;
      const auto sp = event.register_only ? event.register_before.sp : event.before.sp;
      const auto message = event.register_only ? event.register_before.message_register : event.before.message_register;
      const auto next = event.register_only ? event.register_before.next : event.before.next;
      if (value.lr != 0x8223819C || value.sp != sp ||
          value.message_register != message || value.next != next) {
        Count(record_.identity_loss); return Reject();
      }
    } else { Count(record_.handler_unwinds); record_.invalidated = true; }
    return true;
  }
  bool FinishDispatch(DispatchToken token, DispatchReturn value) noexcept {
    if (!DispatchMatch(token)) return false;
    auto& event = record_.dispatches[token.ordinal - 1];
    if (event.depth) return Reject(); // Nested r28 is not the root child register.
    const auto caller = event.register_only ? event.register_entry.caller : event.entry.caller;
    const auto sp = event.register_only ? event.register_entry.sp : event.entry.sp;
    const auto child = event.register_only ? event.register_entry.child_register : event.entry.child_register;
    const auto saved_r31 = event.register_only ? event.register_entry.saved_r31 : event.entry.saved_r31;
    const bool geometry = value.lr == caller && value.sp == sp &&
        value.child_register == child && value.saved_r31 == saved_r31;
    RetireCandidate(value.normal && geometry);
    if (record_.pending_handler) { Count(record_.missing); record_.pending_handler = {}; record_.invalidated = true; }
    event.after = value; event.finished = true; record_.pending_dispatch = {};
    if (value.normal) {
      Count(record_.dispatch_returns);
      if (!geometry) {
        Count(record_.identity_loss); return Reject();
      }
    } else { Count(record_.dispatch_unwinds); record_.invalidated = true; }
    return true;
  }
  bool FinishNestedDispatch(DispatchToken token, NestedDispatchReturn value) noexcept {
    if (!DispatchMatch(token)) return false;
    auto& event = record_.dispatches[token.ordinal - 1];
    if (!event.depth || !event.register_only) return Reject();
    const auto& before = event.nested_entry;
    const bool geometry = value.lr == before.caller && value.sp == before.sp &&
        value.parent_message == before.parent_message && value.saved_r31 == before.saved_r31;
    RetireCandidate(value.normal && geometry);
    if (record_.pending_handler) { Count(record_.missing); record_.pending_handler = {}; record_.invalidated = true; }
    event.nested_after = value; event.finished = true;
    if (!RestoreParent(event)) return false;
    if (value.normal) {
      Count(record_.dispatch_returns);
      if (!geometry) {
        Count(record_.identity_loss); return Reject();
      }
    } else { Count(record_.dispatch_unwinds); record_.invalidated = true; }
    return true;
  }
  bool Finish(Token token, const ChildCertificate& live, bool normal,
              std::uint32_t result, Controls fp) noexcept {
    if (!Match(token)) return false;
    if (!Valid(live) || !Same(record_.parent, live)) { Count(record_.identity_loss); record_.invalidated = true; }
    RetireCandidate(false);
    // Retire every suspended ancestor as missing on a lost outer completion.
    // An unfinished nested call does not silently erase its parent's borrow.
    for (std::uint32_t i = 0; record_.pending_dispatch && i <= kNestedDepthLimit; ++i) {
      if (record_.pending_handler) { Count(record_.missing); record_.pending_handler = {}; }
      const auto current = record_.pending_dispatch;
      Count(record_.missing); record_.invalidated = true;
      if (current.ordinal > record_.dispatch_stored || !RestoreParent(record_.dispatches[current.ordinal - 1])) break;
    }
    if (record_.pending_dispatch || record_.pending_handler) {
      record_.pending_dispatch = {}; record_.pending_handler = {}; Count(record_.identity_loss); record_.invalidated = true;
    }
    for (const auto& p : record_.peers) if (p.prepared && !p.CompleteCopy()) {
      Count(record_.missing); record_.invalidated = true;
    }
    record_.normal_return = normal; record_.result = result; record_.return_controls = fp; record_.active = false;
    if (normal) Count(counters_.normal);
    else { Count(counters_.unwind); record_.invalidated = true; }
    return true;
  }
  void Invalidate(Token t, bool nested = false) noexcept {
    if (Match(t)) { if (nested) Count(record_.nested); Fail(); }
  }
 private:
  static bool Stops(std::uint32_t result) noexcept { return result <= 5 && result != 1; }
  void RetireCandidate(bool contiguous_normal) noexcept {
    const auto token = record_.pending_candidate;
    if (!token) return;
    record_.pending_candidate = {};
    if (token.dispatch != record_.pending_dispatch || token.ordinal > record_.candidate_stored) {
      Count(record_.identity_loss); Reject(); return;
    }
    auto& event = record_.candidates[token.ordinal - 1];
    if (contiguous_normal && !event.admitted && !event.userdata_seen) {
      event.closed = true; Count(record_.candidate_closed);
    } else { Count(record_.missing); record_.invalidated = true; }
  }
  bool RestoreParent(const DispatchEvent& event) noexcept {
    if (!event.depth) { record_.pending_dispatch = {}; return true; }
    const auto p = event.parent_dispatch; const auto h = event.parent_handler;
    if (!p || !h || p.scope != record_.token || h.dispatch != p ||
        p.ordinal >= event.token.ordinal || p.ordinal > record_.dispatch_stored ||
        h.ordinal > record_.handler_stored) {
      record_.pending_dispatch = {}; record_.pending_handler = {};
      Count(record_.identity_loss); return Reject();
    }
    const auto& outer = record_.dispatches[p.ordinal - 1];
    const auto& handler = record_.handlers[h.ordinal - 1];
    if (outer.finished || outer.token != p || outer.depth + 1 != event.depth ||
        handler.finished || handler.token != h || handler.nested_dispatch_ordinal != event.token.ordinal) {
      record_.pending_dispatch = {}; record_.pending_handler = {};
      Count(record_.identity_loss); return Reject();
    }
    record_.pending_dispatch = p; record_.pending_handler = h;
    return true;
  }
  bool Match(Token t) noexcept {
    if (!t || t != record_.token || !record_.active || poisoned_) { Fail(); return false; }
    return true;
  }
  bool Body(Token t, std::uint32_t path, BodySeam at) noexcept {
    if (!Match(t)) return false;
    if (path > 1 || at.child != record_.parent.child || at.sp != record_.parent.entry_sp - 112) {
      Count(record_.identity_loss); Fail(); return false;
    }
    return true;
  }
  bool DispatchGeometry(const DispatchEntry& e) const noexcept {
    const auto& p = record_.parent;
    const bool parser = e.caller == 0x82231D74, queue = e.caller == 0x82233DCC;
    const std::uint32_t frame = parser ? 3280 : 848, message_offset = parser ? 128 : 80;
    return (parser || queue) && p.entry_sp > frame + 128 && e.sp == p.entry_sp - frame &&
        e.owner_table == p.owner + 12 && e.child_register == p.child &&
        task_dispatch::Range(e.message.address, 28) && e.message.address == e.sp + message_offset;
  }
  bool RegisterDispatchGeometry(const RegisterDispatchEntry& e) const noexcept {
    const auto& p = record_.parent;
    const bool parser = e.caller == 0x82231D74, queue = e.caller == 0x82233DCC;
    const std::uint32_t frame = parser ? 3280 : 848, offset = parser ? 128 : 80;
    return (parser || queue) && p.entry_sp > frame + 128 && e.sp == p.entry_sp - frame &&
        e.owner_table == p.owner + 12 && e.child_register == p.child &&
        e.message == e.sp + offset;
  }
  bool DispatchMatch(DispatchToken t) noexcept {
    if (!Match(t.scope)) return false;
    if (!t || t != record_.pending_dispatch || t.ordinal > record_.dispatch_stored) return Reject();
    return true;
  }
  void Readable(bool value) noexcept {
    if (!value) { Count(record_.unreadable); record_.invalidated = true; }
  }
  void Raw(bool value) noexcept { if (!value) Count(record_.raw_mismatches); }
  bool Reject() noexcept { Fail(); return false; }
  void Fail() noexcept { record_.invalidated = true; Count(counters_.errors); }
  void Count(std::uint64_t& value) noexcept {
    task_dispatch::Inc(value, counters_.saturated);
    if (counters_.saturated) { poisoned_ = true; record_.invalidated = record_.saturated = true; }
  }
  Limits limits_{};
  Record record_{};
  Counters counters_{};
  ChildCertificate previous_{};
  std::uint64_t generation_ = 0;
  bool poisoned_ = false, have_previous_ = false;
};
} // namespace thps8::main_owner_message
