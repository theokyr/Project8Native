#include "main_owner_message_census.h"
#include <cassert>
#include <cstdint>
#include <initializer_list>

namespace m = thps8::main_owner_message;
namespace {
constexpr m::Controls fp{0x1F80, 0x1F80};
m::ChildCertificate Certificate() {
  m::ChildCertificate c;
  c.selection.origin = {0x12340, 1, 1, 1, 0x90000000, 0x90000004, 0x8222AACC, 0x10000, 2};
  auto& s = c.selection.selected;
  s.task = 0x90001000; s.vtable = 0x8201D1A8;
  s.target = s.loaded_slot = 0x82141998; s.callback = m::owner::kDispatch;
  s.kind = thps8::task_dispatch::CallbackKind::Offset24;
  s.readable = true; s.epoch = s.task_epoch = 5;
  c.selection.publication = 1; c.selection.ordinal = 4; c.selection.current = true;
  c.callback_token = {1}; c.child_ordinal = 1; c.owner = 0x90010000; c.child = 0x90020000;
  c.entry_sp = c.selection.origin.entry_sp - 352; c.current = true;
  return c;
}
m::BodySeam Body(const m::ChildCertificate& c) { return {c.entry_sp - 112, c.child, fp}; }
m::CopyArguments Arguments(std::uint32_t size = 256) { return {0xA0100000, 0xA0200000, size, size}; }
void Finish(m::Census& census, m::Token t, const m::ChildCertificate& c, bool normal = true) {
  assert(census.Finish(t, c, normal, 0x12340001, {0x9FC0, 0x9FC0}));
}
void Copy(m::Census& census, m::Token t, const m::ChildCertificate& c,
          unsigned path, std::uint32_t size = 256) {
  const auto body = Body(c); const auto args = Arguments(size);
  const auto peer = 0x90030000u + path * 0x2000;
  const auto lr = path ? (size > 256 ? 0x82233FD4u : 0x82233FDCu) :
                         (size > 256 ? 0x82233F80u : 0x82233F88u);
  assert(census.PeerSelected(t, path, body, peer));
  assert(census.CopyPrepared(t, path, body, args));
  assert(census.CopyReturned(t, path, body, {lr, peer, size}));
  assert(census.ResetStored(t, path, body, peer, args.source));
  assert(census.AdvanceStored(t, path, body, args.destination + size, size));
}
void IdentityAndBudgetTests() {
  assert(m::Valid(Certificate()));
  for (unsigned field = 0; field < 10; ++field) {
    auto c = Certificate();
    switch (field) {
      case 0: c.current = false; break;
      case 1: c.child_ordinal = 0; break;
      case 2: c.child_ordinal = 65; break;
      case 3: c.callback_token = {}; break;
      case 4: c.selection.selected.callback = m::owner::kStatistics; break;
      case 5: c.owner = 0; break;
      case 6: c.child = UINT32_MAX - 4; break;
      case 7: c.entry_sp -= 16; break;
      case 8: c.selection.origin.entry_sp = 464; c.entry_sp = 112; break;
      case 9: c.selection.current = false; break;
    }
    assert(!m::Valid(c)); m::Census census; assert(!census.Begin(c, fp));
    assert(census.counters().rejected == 1 && !census.counters().reserved);
  }
  m::Census census; auto c = Certificate();
  for (unsigned i = 1; i <= 130; ++i) {
    c.callback_token.generation = i; c.selection.ordinal = i;
    auto t = census.Begin(c, fp);
    if (i <= 128) { assert(t); Finish(census, t, c); }
    else assert(!t);
  }
  assert(census.counters().reserved == 128 && census.counters().suppressed == 2);
  m::Census stride;
  for (unsigned i = 1; i <= 10; ++i) {
    c.callback_token.generation = i; c.selection.ordinal = i;
    auto t = stride.Begin(c, fp, 10);
    if (i <= 8 || i == 10) { assert(t); Finish(stride, t, c); }
    else assert(!t);
  }
  assert(stride.counters().reserved == 9 && stride.counters().skipped == 1);
  m::Census invalid({0, 32, 64, 10}); assert(invalid.poisoned());
  m::Census generations({128, 32, 64, 1}); c = Certificate();
  auto t = generations.Begin(c, fp); Finish(generations, t, c);
  ++c.child_ordinal; assert(!generations.Begin(c, fp) && generations.poisoned());
}
void EmptySelectedAndBothPathsTests() {
  auto c = Certificate(); m::Census empty; auto t = empty.Begin(c, fp);
  Finish(empty, t, c); assert(empty.record().CompleteObservation());
  assert(!empty.record().selected_peers && !empty.record().copy_returns);
  m::Census null; t = null.Begin(c, fp);
  assert(null.PeerSelected(t, 0, Body(c), 0)); Finish(null, t, c);
  assert(null.record().CompleteObservation() && null.record().RawMatches());
  assert(!null.record().prepared_copies); // Selected-null is not consumption.
  m::Census nonpositive; t = nonpositive.Begin(c, fp);
  assert(nonpositive.PeerSelected(t, 0, Body(c), 0x90030000));
  assert(nonpositive.PeerSelected(t, 1, Body(c), 0x90032000));
  Finish(nonpositive, t, c); assert(nonpositive.record().CompleteObservation());
  assert(nonpositive.record().selected_peers == 2 && nonpositive.record().copy_returns == 0);
  m::Census both; t = both.Begin(c, fp);
  Copy(both, t, c, 0, 256); Copy(both, t, c, 1, 257); Finish(both, t, c);
  const auto& r = both.record();
  assert(r.CompleteObservation() && r.RawMatches());
  assert(r.prepared_copies == 2 && r.copy_returns == 2 && r.resets == 2 && r.advances == 2);
  assert(r.peers[0].copy_target == 0x8262C2B0 && r.peers[1].copy_target == 0x823A8C98);
  assert(r.result == 0x12340001 && r.return_controls.host == 0x9FC0);
}
void RawMismatchAndWrapTests() {
  auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp); auto b = Body(c);
  assert(census.PeerSelected(t, 0, b, 0x90030000));
  auto args = Arguments(256); args.size_register = 7; args.destination = 0xFFFFFF80;
  assert(census.CopyPrepared(t, 0, b, args));
  assert(census.CopyReturned(t, 0, b, {0x82233F80, 0x90032000, 3}));
  assert(census.ResetStored(t, 0, b, 0x90034000, 0xA0300000));
  assert(census.AdvanceStored(t, 0, b, 0x80, 256)); // Exact modulo-u32 destination sum.
  Finish(census, t, c);
  const auto& r = census.record(); const auto& p = r.peers[0];
  assert(r.CompleteObservation() && !r.RawMatches() && r.raw_mismatches == 5);
  assert(p.cursor_matches && p.arguments.size_register == 7 && p.return_size == 3);
  assert(p.peer == 0x90030000 && p.reset_peer == 0x90032000 && p.stored_peer == 0x90034000);
  assert(p.reset_base == 0xA0300000 && p.new_cursor == 0x80);
  m::Census zero; t = zero.Begin(c, fp); Copy(zero, t, c, 0, 0); Finish(zero, t, c);
  assert(zero.record().CompleteObservation() && !zero.record().RawMatches());
  assert(zero.record().raw_mismatches == 1 && !zero.record().peers[0].positive_size);
  m::Census impossible; t = impossible.Begin(c, fp);
  assert(impossible.PeerSelected(t, 0, b, 0));
  assert(impossible.PeerSelected(t, 1, b, 0)); Finish(impossible, t, c);
  assert(impossible.record().CompleteObservation() && impossible.record().raw_mismatches == 1);
}
void MissingWrongAndLateTests() {
  auto c = Certificate(); auto b = Body(c);
  for (unsigned phases = 1; phases <= 3; ++phases) {
    m::Census census; auto t = census.Begin(c, fp);
    assert(census.PeerSelected(t, 0, b, 0x90030000));
    assert(census.CopyPrepared(t, 0, b, Arguments()));
    if (phases >= 2) assert(census.CopyReturned(t, 0, b, {0x82233F88, 0x90030000, 256}));
    if (phases >= 3) assert(census.ResetStored(t, 0, b, 0x90030000, Arguments().source));
    Finish(census, t, c);
    assert(!census.record().CompleteObservation() && census.record().missing == 1);
  }
  m::Census order; auto t = order.Begin(c, fp);
  assert(!order.CopyPrepared(t, 0, b, Arguments()));
  Copy(order, t, c, 0); Finish(order, t, c); assert(!order.record().CompleteObservation());
  m::Census wrong; t = wrong.Begin(c, fp); b.sp -= 16;
  assert(!wrong.PeerSelected(t, 0, b, 0)); assert(wrong.record().identity_loss);
  Finish(wrong, t, c); assert(!wrong.record().CompleteObservation());
  m::Census bad_path; t = bad_path.Begin(c, fp);
  assert(!bad_path.PeerSelected(t, 2, Body(c), 0)); Finish(bad_path, t, c);
  assert(!bad_path.record().CompleteObservation());
  m::Census bad_lr; t = bad_lr.Begin(c, fp); b = Body(c);
  assert(bad_lr.PeerSelected(t, 0, b, 0x90030000));
  assert(bad_lr.CopyPrepared(t, 0, b, Arguments()));
  assert(!bad_lr.CopyReturned(t, 0, b, {0x82233FDC, 0x90030000, 256}));
  assert(bad_lr.record().peers[0].return_lr == 0x82233FDC);
  Finish(bad_lr, t, c); assert(!bad_lr.record().CompleteObservation());
  m::Census unwind; t = unwind.Begin(c, fp); Finish(unwind, t, c, false);
  assert(!unwind.record().CompleteObservation() && unwind.counters().unwind == 1);
  m::Census nested; t = nested.Begin(c, fp); assert(!nested.Begin(c, fp));
  Finish(nested, t, c); assert(nested.record().nested && !nested.record().CompleteObservation());
  m::Census repeat; t = repeat.Begin(c, fp); Finish(repeat, t, c);
  assert(!repeat.Finish(t, c, true, 0, fp)); assert(!repeat.Begin(c, fp));
  ++c.child_ordinal; auto fresh = repeat.Begin(c, fp); assert(fresh);
  assert(!repeat.PeerSelected(t, 0, Body(c), 0)); Finish(repeat, fresh, c);
  assert(!repeat.record().CompleteObservation()); // A late old token cannot act on fresh state.
}
m::DispatchEntry Dispatch(const m::ChildCertificate& c, bool parser = true) {
  m::DispatchEntry e;
  e.caller = parser ? 0x82231D74 : 0x82233DCC;
  e.sp = c.entry_sp - (parser ? 3280 : 848); e.owner_table = c.owner + 12;
  e.child_register = c.child; e.saved_r31 = 0x40000;
  e.message = {e.sp + (parser ? 128u : 80u), 7, 12, c.owner, c.child, 2, 3, true};
  e.controls = fp; return e;
}
m::HandlerInput Handler(const m::DispatchEntry& d) {
  m::HandlerInput h;
  h.sp = d.sp - 128; h.argument = h.message_register = d.message.address;
  h.target = 0x82301234; h.next = 0x40010; h.message = d.message;
  h.handler = {0xA1000000, h.target, h.message.userdata, h.message.flags, true}; h.controls = fp;
  return h;
}
m::HandlerReturn Returned(const m::HandlerInput& h) {
  return {h.sp, 0x8223819C, h.message_register, h.next, 5, true, {0x9FC0, 0x9FC0}};
}
m::DispatchReturn Returned(const m::DispatchEntry& d) {
  return {d.caller, d.sp, d.child_register, d.saved_r31, 5, true, fp};
}
// These exercise the authored future value API only. Initial V318 runtime
// enables peer seams, not message/handler hooks; synthetic tests add no coverage.
void DispatchValueOnlyTests() {
  auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
  for (bool parser : {true, false}) {
    auto d = Dispatch(c, parser); auto dt = census.BeginDispatch(t, d); assert(dt);
    auto h = Handler(d); auto ht = census.SelectHandler(dt, h); assert(ht);
    assert(census.ReturnHandler(ht, Returned(h)));
    assert(census.FinishDispatch(dt, Returned(d)));
  }
  Finish(census, t, c); assert(census.record().CompleteObservation() && census.record().RawMatches());
  assert(census.record().dispatch_returns == 2 && census.record().handler_returns == 2);
  assert(census.record().handlers[0].after.result == 5);
  m::Census lost; t = lost.Begin(c, fp); auto d = Dispatch(c); auto dt = lost.BeginDispatch(t, d);
  assert(lost.SelectHandler(dt, Handler(d))); assert(lost.FinishDispatch(dt, Returned(d)));
  Finish(lost, t, c); assert(!lost.record().CompleteObservation() && lost.record().missing);
  m::Census recursive; t = recursive.Begin(c, fp); dt = recursive.BeginDispatch(t, d); assert(dt);
  assert(!recursive.BeginDispatch(t, d)); assert(recursive.FinishDispatch(dt, Returned(d)));
  Finish(recursive, t, c); assert(!recursive.record().CompleteObservation());
  m::Census limit({128, 1, 1, UINT64_MAX - 1}); t = limit.Begin(c, fp);
  dt = limit.BeginDispatch(t, d); auto ht = limit.SelectHandler(dt, Handler(d));
  assert(limit.ReturnHandler(ht, Returned(Handler(d))));
  assert(!limit.SelectHandler(dt, Handler(d)) && limit.record().lost == 1);
  assert(limit.FinishDispatch(dt, Returned(d))); assert(!limit.BeginDispatch(t, d));
  Finish(limit, t, c); assert(!limit.record().CompleteObservation() && limit.record().lost == 2);
  m::Census raw; t = raw.Begin(c, fp); dt = raw.BeginDispatch(t, d); auto h = Handler(d);
  h.target ^= 4; h.message.userdata ^= 1; h.handler.admission_mask = 0;
  ht = raw.SelectHandler(dt, h); assert(raw.ReturnHandler(ht, Returned(h)));
  assert(raw.FinishDispatch(dt, Returned(d))); Finish(raw, t, c);
  assert(raw.record().CompleteObservation() && raw.record().raw_mismatches == 3);
}
m::RegisterDispatchEntry RegisterDispatch(const m::ChildCertificate& c, bool parser = true) {
  const auto d = Dispatch(c, parser);
  return {d.caller, d.sp, d.owner_table, d.child_register, d.saved_r31, d.message.address, fp};
}
m::RegisterHandlerInput RegisterHandler(const m::RegisterDispatchEntry& d) {
  return {d.sp - 128, d.message, d.message, 0xA1000000, 0x82301234, 0x40010, fp};
}
m::HandlerReturn Returned(const m::RegisterHandlerInput& h) {
  return {h.sp, 0x8223819C, h.message_register, h.next, 0xDEAD0000, true, {0x9FC0, 0x9FC0}};
}
m::DispatchReturn Returned(const m::RegisterDispatchEntry& d) {
  return {d.caller, d.sp, d.child_register, d.saved_r31, 0xBEEF0100, true, fp};
}
// Synthetic register evidence only: neither successful transitions nor pointer
// values establish guest metadata, payload effects or actual game coverage.
void RegisterDispatchAndHandlerTests() {
  auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
  for (bool parser : {true, false}) {
    auto d = RegisterDispatch(c, parser); auto dt = census.BeginRegisterDispatch(t, d); assert(dt);
    for (unsigned i = 0; i < 2; ++i) {
      auto h = RegisterHandler(d); h.handler += i * 32; h.target += i * 4;
      auto ht = census.SelectRegisterHandler(dt, h); assert(ht);
      assert(census.ReturnHandler(ht, Returned(h)));
    }
    assert(census.FinishDispatch(dt, Returned(d)));
  }
  Finish(census, t, c); const auto& r = census.record();
  assert(r.CompleteObservation() && r.RawMatches());
  assert(r.dispatch_entries == 2 && r.dispatch_returns == 2 && r.handler_entries == 4 && r.handler_returns == 4);
  assert(r.dispatches[0].register_only && r.dispatches[1].register_entry.caller == 0x82233DCC);
  assert(r.handlers[3].token.dispatch.ordinal == 2 && r.handlers[3].token.ordinal == 4);
  for (const auto& e : r.handlers) {
    assert(!e.before.message.readable && !e.before.handler.readable);
    assert(!e.target_matches && !e.userdata_matches && !e.admission_matches);
  }
  assert(!r.dispatches[0].entry.message.readable && !r.dispatches[0].entry.message.address);
  assert(r.handlers[0].after.result == 0xDEAD0000 && r.dispatches[0].after.result == 0xBEEF0100);
  assert(r.handlers[0].after.controls.host == 0x9FC0); // Call may change controls.
  m::Census raw; t = raw.Begin(c, fp); auto d = RegisterDispatch(c);
  auto dt = raw.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
  h.argument ^= 4; h.target = 0; h.handler = UINT32_MAX;
  auto ht = raw.SelectRegisterHandler(dt, h); assert(ht);
  assert(raw.ReturnHandler(ht, Returned(h))); assert(raw.FinishDispatch(dt, Returned(d)));
  Finish(raw, t, c); assert(raw.record().CompleteObservation() && raw.record().raw_mismatches == 1);
  assert(raw.record().handlers[0].register_before.handler == UINT32_MAX);
  assert(raw.record().handlers[0].register_before.target == 0); // Raw actual CTR, not a validated target.
}
void RegisterGeometryAndLifecycleTests() {
  auto c = Certificate();
  for (bool parser : {true, false}) for (unsigned field = 0; field < 5; ++field) {
    m::Census census; auto t = census.Begin(c, fp); auto d = RegisterDispatch(c, parser);
    switch (field) {
      case 0: d.caller ^= 4; break;
      case 1: d.sp -= 16; break;
      case 2: d.owner_table ^= 4; break;
      case 3: d.child_register ^= 4; break;
      case 4: d.message ^= 4; break;
    }
    assert(!census.BeginRegisterDispatch(t, d)); Finish(census, t, c);
    assert(!census.record().CompleteObservation() && census.record().identity_loss == 1);
  }
  for (bool parser : {true, false}) {
    auto low = c; low.entry_sp = (parser ? 3280u : 848u) + 128;
    low.selection.origin.entry_sp = low.entry_sp + 352;
    // The parent list itself requires aligned SP; use the highest aligned
    // child entry below the strict dispatcher-frame threshold.
    low.entry_sp &= ~15u; low.selection.origin.entry_sp = low.entry_sp + 352;
    m::Census census; auto t = census.Begin(low, fp); assert(t);
    assert(!census.BeginRegisterDispatch(t, RegisterDispatch(low, parser)));
    Finish(census, t, low); assert(!census.record().CompleteObservation());
  }
  for (unsigned field = 0; field < 4; ++field) {
    m::Census census; auto t = census.Begin(c, fp); auto d = RegisterDispatch(c);
    auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    auto ht = census.SelectRegisterHandler(dt, h); auto ret = Returned(h);
    switch (field) {
      case 0: ret.lr ^= 4; break;
      case 1: ret.sp -= 16; break;
      case 2: ret.message_register ^= 4; break;
      case 3: ret.next ^= 4; break;
    }
    assert(!census.ReturnHandler(ht, ret)); assert(census.record().handlers[0].finished);
    assert(census.record().handlers[0].after.result == ret.result);
    assert(census.FinishDispatch(dt, Returned(d))); Finish(census, t, c);
    assert(!census.record().CompleteObservation() && census.record().handler_returns == 1);
  }
  for (unsigned field = 0; field < 4; ++field) {
    m::Census census; auto t = census.Begin(c, fp); auto d = RegisterDispatch(c, false);
    auto dt = census.BeginRegisterDispatch(t, d); auto ret = Returned(d);
    switch (field) {
      case 0: ret.lr ^= 4; break;
      case 1: ret.sp -= 16; break;
      case 2: ret.child_register ^= 4; break;
      case 3: ret.saved_r31 ^= 4; break;
    }
    assert(!census.FinishDispatch(dt, ret)); Finish(census, t, c);
    assert(!census.record().CompleteObservation() && census.record().dispatch_returns == 1);
    assert(census.record().dispatches[0].after.result == ret.result);
  }
  {
    m::Census census; auto t = census.Begin(c, fp); auto d = RegisterDispatch(c);
    auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d); h.sp -= 16;
    assert(!census.SelectRegisterHandler(dt, h)); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(!census.record().CompleteObservation());
    assert(census.record().handler_entries == 1 && !census.record().handler_stored);
  }
  {
    m::Census census; auto t = census.Begin(c, fp); auto d = RegisterDispatch(c);
    auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    auto ht = census.SelectRegisterHandler(dt, h); assert(census.ReturnHandler(ht, Returned(h)));
    assert(!census.ReturnHandler(ht, Returned(h)));
    assert(census.FinishDispatch(dt, Returned(d))); assert(!census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(!census.record().CompleteObservation());
    assert(!census.SelectRegisterHandler(dt, h));
  }
  for (unsigned mode = 0; mode < 7; ++mode) {
    m::Census census; auto t = census.Begin(c, fp); auto d = RegisterDispatch(c);
    auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    auto ht = census.SelectRegisterHandler(dt, h); assert(ht);
    if (mode == 0) assert(!census.BeginRegisterDispatch(t, d));
    if (mode == 1) assert(!census.SelectRegisterHandler(dt, h));
    if (mode == 2) { auto wrong = ht; ++wrong.ordinal; assert(!census.ReturnHandler(wrong, Returned(h))); }
    if (mode == 3) { auto ret = Returned(h); ret.normal = false; assert(census.ReturnHandler(ht, ret)); }
    if (mode == 4) assert(!census.SelectHandler(dt, Handler(Dispatch(c))));
    if (mode != 3 && mode != 5) assert(census.ReturnHandler(ht, Returned(h)));
    auto ret = Returned(d); if (mode == 6) ret.normal = false;
    assert(census.FinishDispatch(dt, ret)); Finish(census, t, c);
    assert(!census.record().CompleteObservation());
  }
  m::Census metadata; auto t = metadata.Begin(c, fp); auto d = Dispatch(c);
  auto dt = metadata.BeginDispatch(t, d);
  assert(!metadata.SelectRegisterHandler(dt, RegisterHandler(RegisterDispatch(c))));
  assert(metadata.FinishDispatch(dt, Returned(d))); Finish(metadata, t, c);
  assert(!metadata.record().CompleteObservation());
}
void RegisterLimitsAndLateTests() {
  auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
  auto d = RegisterDispatch(c); auto h = RegisterHandler(d); m::HandlerToken first{};
  for (unsigned i = 1; i <= 32; ++i) {
    auto dt = census.BeginRegisterDispatch(t, d); assert(dt && dt.ordinal == i);
    for (unsigned j = 0; j < 2; ++j) {
      auto ht = census.SelectRegisterHandler(dt, h); assert(ht);
      if (!first) first = ht;
      assert(census.ReturnHandler(ht, Returned(h)));
    }
    assert(census.FinishDispatch(dt, Returned(d)));
  }
  assert(!census.BeginRegisterDispatch(t, d)); Finish(census, t, c);
  assert(census.record().dispatch_stored == 32 && census.record().handler_stored == 64);
  assert(census.record().lost == 1 && !census.record().CompleteObservation());
  ++c.child_ordinal; auto fresh = census.Begin(c, fp); assert(fresh);
  assert(!census.ReturnHandler(first, Returned(h))); Finish(census, fresh, c);
  assert(!census.record().CompleteObservation());
  m::Census handlers; t = handlers.Begin(c, fp); auto dt = handlers.BeginRegisterDispatch(t, d);
  for (unsigned i = 0; i < 64; ++i) {
    auto ht = handlers.SelectRegisterHandler(dt, h); assert(ht);
    assert(handlers.ReturnHandler(ht, Returned(h)));
  }
  assert(!handlers.SelectRegisterHandler(dt, h)); assert(handlers.FinishDispatch(dt, Returned(d)));
  Finish(handlers, t, c); assert(handlers.record().handler_entries == 65 && handlers.record().lost == 1);
  assert(!handlers.record().CompleteObservation());
  m::Census abandoned; t = abandoned.Begin(c, fp); dt = abandoned.BeginRegisterDispatch(t, d);
  auto old = abandoned.SelectRegisterHandler(dt, h); assert(old);
  assert(abandoned.AbandonHandler(old)); assert(abandoned.record().missing == 1);
  assert(!abandoned.record().handlers[0].finished && !abandoned.record().handlers[0].after.result);
  assert(!abandoned.AbandonHandler(old)); assert(abandoned.record().missing == 1);
  auto next = abandoned.SelectRegisterHandler(dt, h); assert(next && next.ordinal == 2);
  assert(!abandoned.ReturnHandler(old, Returned(h))); // Cannot consume the new pending slot.
  assert(abandoned.ReturnHandler(next, Returned(h)));
  assert(!abandoned.record().handlers[0].finished && abandoned.record().handlers[1].finished);
  assert(abandoned.FinishDispatch(dt, Returned(d))); Finish(abandoned, t, c);
  assert(!abandoned.record().CompleteObservation() && abandoned.record().handler_returns == 1);
  m::Census dispatch_lost; t = dispatch_lost.Begin(c, fp);
  auto old_dispatch = dispatch_lost.BeginRegisterDispatch(t, d);
  auto old_handler = dispatch_lost.SelectRegisterHandler(old_dispatch, h); assert(old_handler);
  assert(dispatch_lost.AbandonDispatch(old_dispatch)); assert(dispatch_lost.record().missing == 2);
  assert(!dispatch_lost.AbandonDispatch(old_dispatch)); assert(dispatch_lost.record().missing == 2);
  auto new_dispatch = dispatch_lost.BeginRegisterDispatch(t, d); assert(new_dispatch);
  assert(!dispatch_lost.FinishDispatch(old_dispatch, Returned(d)));
  assert(!dispatch_lost.ReturnHandler(old_handler, Returned(h)));
  assert(dispatch_lost.FinishDispatch(new_dispatch, Returned(d))); Finish(dispatch_lost, t, c);
  assert(!dispatch_lost.record().CompleteObservation() && dispatch_lost.record().dispatch_returns == 1);
  assert(!dispatch_lost.record().dispatches[0].finished && !dispatch_lost.record().handlers[0].finished);
}
m::RegisterNestedDispatchEntry NestedEntry(const m::ChildCertificate& c, const m::RegisterHandlerInput& h) {
  const auto sp = h.sp - 704;
  return {0x822383C4, sp, c.owner + 12, h.argument, 0x82970000, sp + 96, fp};
}
m::NestedDispatchReturn Returned(const m::RegisterNestedDispatchEntry& d) {
  return {d.caller, d.sp, d.parent_message, d.saved_r31, 0xCAFE0001, true, {0x9FC0, 0x9FC0}};
}
m::RegisterHandlerInput NestedHandler(const m::RegisterNestedDispatchEntry& d) {
  return {d.sp - 128, d.message, d.message, 0xA2000000, 0x82238208, 0x50000, fp};
}
void NestedCertifiedRouteTests() {
  for (bool parser : {true, false}) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
    auto d = RegisterDispatch(c, parser); auto dt = census.BeginRegisterDispatch(t, d);
    auto h = RegisterHandler(d); h.target = 0x82238208;
    auto ht = census.SelectRegisterHandler(dt, h); auto nd = NestedEntry(c, h);
    auto nt = census.BeginNestedRegisterDispatch(ht, nd); assert(nt && nt.ordinal == 2);
    assert(census.record().pending_dispatch == nt && !census.record().pending_handler);
    assert(census.record().handlers[0].nested_dispatch_ordinal == 2 && !census.record().handlers[0].finished);
    auto nh = NestedHandler(nd); nh.target = 0x82345678;
    auto nht = census.SelectRegisterHandler(nt, nh); assert(nht);
    assert(census.ReturnHandler(nht, Returned(nh)));
    assert(census.FinishNestedDispatch(nt, Returned(nd)));
    assert(census.record().pending_dispatch == dt && census.record().pending_handler == ht);
    assert(census.record().handler_returns == 1 && !census.record().handlers[0].finished);
    assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); const auto& r = census.record();
    assert(r.CompleteObservation() && r.RawMatches() && !r.nested);
    assert(r.nested_dispatches == 1 && r.max_dispatch_depth == 1);
    assert(r.dispatches[1].parent_dispatch == dt && r.dispatches[1].parent_handler == ht);
    assert(r.dispatches[1].nested_after.parent_message == h.argument);
    assert(r.dispatches[1].nested_after.result == 0xCAFE0001 && !r.dispatches[1].after.normal);
    assert(!r.dispatches[1].register_entry.child_register && !r.dispatches[1].entry.message.readable);
  }
}
void NestedWrongAncestryAndGeometryTests() {
  for (unsigned field = 0; field < 9; ++field) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d);
    auto h = RegisterHandler(d); h.target = field == 6 ? 0x82345678 : 0x82238208;
    auto ht = census.SelectRegisterHandler(dt, h); auto nd = NestedEntry(c, h); auto parent = ht;
    switch (field) {
      case 0: nd.caller ^= 4; break;
      case 1: nd.sp -= 16; break;
      case 2: nd.owner_table ^= 4; break;
      case 3: nd.parent_message ^= 4; break;
      case 4: nd.saved_r31 ^= 4; break;
      case 5: nd.message ^= 4; break;
      case 7: ++parent.ordinal; break;
      case 8: ++parent.dispatch.ordinal; break;
    }
    assert(!census.BeginNestedRegisterDispatch(parent, nd));
    assert(census.record().nested == 1 && census.record().identity_loss == 1);
    assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(!census.record().CompleteObservation() && !census.record().nested_dispatches);
  }
  for (bool valid : {false, true}) {
    auto c = Certificate(); c.entry_sp = valid ? 1824 : 1808; c.selection.origin.entry_sp = c.entry_sp + 352;
    m::Census census; auto t = census.Begin(c, fp); assert(t);
    auto d = RegisterDispatch(c, false); auto dt = census.BeginRegisterDispatch(t, d); assert(dt);
    auto h = RegisterHandler(d); h.target = 0x82238208; auto ht = census.SelectRegisterHandler(dt, h);
    auto nd = NestedEntry(c, h); auto nt = census.BeginNestedRegisterDispatch(ht, nd);
    assert(bool(nt) == valid);
    if (nt) assert(census.FinishNestedDispatch(nt, Returned(nd)));
    assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(census.record().CompleteObservation() == valid);
  }
}
void NestedRestorationAndRetirementTests() {
  for (unsigned field = 0; field < 4; ++field) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d);
    auto h = RegisterHandler(d); h.target = 0x82238208; auto ht = census.SelectRegisterHandler(dt, h);
    auto nd = NestedEntry(c, h); auto nt = census.BeginNestedRegisterDispatch(ht, nd); auto ret = Returned(nd);
    switch (field) {
      case 0: ret.lr ^= 4; break;
      case 1: ret.sp -= 16; break;
      case 2: ret.parent_message ^= 4; break;
      case 3: ret.saved_r31 ^= 4; break;
    }
    assert(!census.FinishNestedDispatch(nt, ret));
    assert(census.record().dispatches[1].finished && census.record().dispatches[1].nested_after.result == ret.result);
    assert(census.record().pending_handler == ht);
    assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(!census.record().CompleteObservation() && census.record().identity_loss == 1);
  }
  for (unsigned mode = 0; mode < 9; ++mode) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d);
    auto h = RegisterHandler(d); h.target = 0x82238208; auto ht = census.SelectRegisterHandler(dt, h);
    auto nd = NestedEntry(c, h); auto nt = census.BeginNestedRegisterDispatch(ht, nd); assert(nt);
    if (mode == 0) assert(!census.ReturnHandler(ht, Returned(h))); // Parent cannot return through active child.
    if (mode == 1) assert(!census.AbandonHandler(ht));
    if (mode == 2) assert(!census.FinishDispatch(nt, Returned(d))); // No r28/child conflation.
    if (mode == 3) assert(!census.FinishNestedDispatch(dt, Returned(nd))); // Not stack top.
    if (mode == 4) {
      assert(census.AbandonDispatch(nt)); assert(census.record().missing == 1);
      assert(!census.FinishNestedDispatch(nt, Returned(nd)));
    } else {
      auto ret = Returned(nd); if (mode == 5) ret.normal = false;
      if (mode == 6) ret.parent_message ^= 4;
      const bool finished = census.FinishNestedDispatch(nt, ret); assert(finished == (mode != 6));
    }
    assert(census.record().pending_handler == ht && census.record().pending_dispatch == dt);
    if (mode == 7) assert(!census.BeginNestedRegisterDispatch(ht, nd)); // One direct383C0 per parent call.
    if (mode == 8) assert(!census.FinishNestedDispatch(nt, Returned(nd))); // No duplicate completion.
    assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(!census.record().CompleteObservation());
  }
  auto c = Certificate(); m::Census missing; auto t = missing.Begin(c, fp);
  auto d = RegisterDispatch(c); auto dt = missing.BeginRegisterDispatch(t, d);
  auto h = RegisterHandler(d); h.target = 0x82238208; auto ht = missing.SelectRegisterHandler(dt, h);
  auto nd = NestedEntry(c, h); auto nt = missing.BeginNestedRegisterDispatch(ht, nd); assert(nt);
  auto nh = NestedHandler(nd); assert(missing.SelectRegisterHandler(nt, nh));
  Finish(missing, t, c);
  assert(missing.record().missing == 4 && !missing.record().pending_handler && !missing.record().pending_dispatch);
  assert(!missing.record().CompleteObservation());
}
void NestedDepthBoundTests() {
  for (bool overflow : {false, true}) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d);
    std::array<m::DispatchToken, 5> dispatches{dt};
    std::array<m::HandlerToken, 5> handlers{};
    std::array<m::RegisterHandlerInput, 5> inputs{};
    std::array<m::RegisterNestedDispatchEntry, 5> entries{};
    inputs[0] = RegisterHandler(d); inputs[0].target = 0x82238208;
    for (unsigned depth = 0; depth < 4; ++depth) {
      handlers[depth] = census.SelectRegisterHandler(dispatches[depth], inputs[depth]); assert(handlers[depth]);
      entries[depth + 1] = NestedEntry(c, inputs[depth]);
      dispatches[depth + 1] = census.BeginNestedRegisterDispatch(handlers[depth], entries[depth + 1]);
      assert(dispatches[depth + 1]); inputs[depth + 1] = NestedHandler(entries[depth + 1]);
    }
    if (overflow) {
      handlers[4] = census.SelectRegisterHandler(dispatches[4], inputs[4]);
      assert(!census.BeginNestedRegisterDispatch(handlers[4], NestedEntry(c, inputs[4])));
      assert(census.record().lost == 1 && census.record().nested == 1);
      assert(census.ReturnHandler(handlers[4], Returned(inputs[4])));
    }
    for (unsigned depth = 4; depth > 0; --depth) {
      assert(census.FinishNestedDispatch(dispatches[depth], Returned(entries[depth])));
      assert(census.record().pending_handler == handlers[depth - 1]);
      assert(census.ReturnHandler(handlers[depth - 1], Returned(inputs[depth - 1])));
    }
    assert(census.FinishDispatch(dt, Returned(d))); Finish(census, t, c);
    assert(census.record().nested_dispatches == 4 && census.record().max_dispatch_depth == 4);
    assert(census.record().CompleteObservation() == !overflow);
  }
}
m::RegisterPredicateInput PredicateInput(const m::RegisterHandlerInput& h,
    std::uint32_t mask = 0, std::uint32_t flags = 0) {
  return {h.sp, mask, flags, h.handler, h.message_register, h.next, fp};
}
m::RegisterUserdataInput UserdataInput(const m::RegisterHandlerInput& h, std::uint32_t userdata = 0) {
  return {h.sp, userdata, h.handler, h.message_register, h.next, fp};
}
m::HandlerToken Admitted(m::Census& census, m::DispatchToken dt, const m::RegisterHandlerInput& h) {
  assert(census.Predicate(dt, PredicateInput(h)));
  assert(census.UserdataStored(dt, UserdataInput(h)));
  auto ht = census.SelectRegisterHandler(dt, h); assert(ht); return ht;
}
void PredicateCoverageTests() {
  for (bool parser : {false, true}) {
    for (auto flags : {0u, 1u, 0x80000000u, UINT32_MAX}) {
      auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp, 1, true);
      auto d = RegisterDispatch(c, parser); auto dt = census.BeginRegisterDispatch(t, d);
      auto h = RegisterHandler(d); h.next = 0;
      auto ct = census.Predicate(dt, PredicateInput(h, flags, flags)); assert(ct);
      assert(census.UserdataStored(dt, UserdataInput(h, UINT32_MAX)));
      auto ht = census.SelectRegisterHandler(dt, h); assert(ht);
      assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
      Finish(census, t, c); const auto& r = census.record();
      assert(r.CompleteObservation() && r.RawMatches());
      assert(r.candidate_entries == 1 && r.candidate_admitted == 1 && r.candidate_rejected == 0);
      assert(r.candidate_closed == 1 && r.candidate_linked == 1 && r.userdata_stores == 1);
      assert(r.candidates[0].handler_ordinal == 1 && r.handlers[0].candidate_ordinal == 1);
      assert(r.candidates[0].userdata.userdata == UINT32_MAX); // Opaque, not a pointer certificate.
    }
  }
  // Repeated numeric addresses are separate cycles; skipped and admitted may interleave.
  auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp, 1, true);
  auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
  h.next = h.handler;
  assert(census.Predicate(dt, PredicateInput(h, 0, 1)));
  assert(!census.record().candidates[0].closed);
  auto ht = Admitted(census, dt, h); assert(census.record().candidates[0].closed);
  assert(census.ReturnHandler(ht, Returned(h)));
  h.next = 0; assert(census.Predicate(dt, PredicateInput(h, 0, 0x80000000)));
  assert(census.FinishDispatch(dt, Returned(d))); Finish(census, t, c);
  assert(census.record().CompleteObservation() && census.record().RawMatches());
  assert(census.record().candidate_rejected == 2 && census.record().candidate_closed == 3);
}
void PredicateMissingAndRawTests() {
  for (unsigned mode = 0; mode < 10; ++mode) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp, 1, true);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    h.next = 0;
    if (mode == 0) assert(!census.SelectRegisterHandler(dt, h));
    else if (mode == 1) assert(!census.UserdataStored(dt, UserdataInput(h)));
    else {
      auto p = PredicateInput(h);
      if (mode == 8) p.sp -= 16;
      const auto ct = census.Predicate(dt, p); assert(bool(ct) == (mode != 8));
      if (mode == 3) assert(!census.SelectRegisterHandler(dt, h));
      if (mode == 4 || mode == 5 || mode == 6 || mode == 9) {
        assert(census.UserdataStored(dt, UserdataInput(h)));
        if (mode == 5) assert(!census.UserdataStored(dt, UserdataInput(h)));
        if (mode == 6) { auto wrong = h; wrong.sp -= 16; assert(!census.SelectRegisterHandler(dt, wrong)); }
        if (mode == 9) { assert(census.AbandonDispatch(dt)); dt = {}; }
      }
      if (mode == 7) { auto u = UserdataInput(h); u.sp -= 16; assert(!census.UserdataStored(dt, u)); }
    }
    if (dt) assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c); assert(!census.record().CompleteObservation());
    assert(!census.record().pending_candidate);
  }
  for (unsigned field = 0; field < 5; ++field) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp, 1, true);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    auto p = PredicateInput(h); auto u = UserdataInput(h);
    if (field == 0) p.message ^= 4;
    if (field == 1) u.handler ^= 4;
    if (field == 2) u.message ^= 4;
    if (field == 3) u.next ^= 4;
    assert(census.Predicate(dt, p)); assert(census.UserdataStored(dt, u));
    if (field == 4) h.handler ^= 4;
    auto ht = census.SelectRegisterHandler(dt, h); assert(ht);
    assert(census.ReturnHandler(ht, Returned(h))); assert(census.FinishDispatch(dt, Returned(d)));
    Finish(census, t, c);
    assert(census.record().CompleteObservation() && !census.record().RawMatches());
    assert(census.record().raw_mismatches == (field == 4 ? 1 : 2));
  }
  // A forged store/selection after a rejected predicate is retained but never complete.
  auto c = Certificate(); m::Census bad; auto t = bad.Begin(c, fp, 1, true);
  auto d = RegisterDispatch(c); auto dt = bad.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
  assert(bad.Predicate(dt, PredicateInput(h, 0, 1))); assert(bad.UserdataStored(dt, UserdataInput(h)));
  auto ht = bad.SelectRegisterHandler(dt, h); assert(ht); assert(bad.ReturnHandler(ht, Returned(h)));
  assert(bad.FinishDispatch(dt, Returned(d))); Finish(bad, t, c);
  assert(!bad.record().CompleteObservation() && bad.record().raw_mismatches == 2);
  for (bool admitted : {false, true}) {
    m::Census wrong; t = wrong.Begin(c, fp, 1, true); dt = wrong.BeginRegisterDispatch(t, d);
    auto p = PredicateInput(h, 0, admitted ? 0 : 1); p.sp -= 16;
    assert(!wrong.Predicate(dt, p)); assert(!wrong.record().pending_candidate);
    auto u = UserdataInput(h); u.sp = p.sp;
    assert(!wrong.UserdataStored(dt, u));
    assert(wrong.Predicate(dt, PredicateInput(h, 0, 1)));
    assert(!wrong.record().candidates[0].closed && !wrong.record().candidates[0].userdata_seen);
    assert(!wrong.record().candidates[0].handler_ordinal);
    assert(wrong.FinishDispatch(dt, Returned(d))); Finish(wrong, t, c);
    assert(!wrong.record().CompleteObservation() && wrong.record().missing == 1);
  }
  m::Census broken_next; t = broken_next.Begin(c, fp, 1, true); dt = broken_next.BeginRegisterDispatch(t, d);
  h.next = h.handler;
  assert(broken_next.Predicate(dt, PredicateInput(h, 0, 1)));
  auto invalid_next = PredicateInput(h, 0, 1); invalid_next.sp -= 16;
  assert(!broken_next.Predicate(dt, invalid_next));
  assert(!broken_next.record().candidates[0].closed && !broken_next.record().candidates[1].closed);
  assert(!broken_next.record().pending_candidate && broken_next.record().missing == 2);
  assert(broken_next.FinishDispatch(dt, Returned(d))); Finish(broken_next, t, c);
}
void PredicateBoundsNestedAndRetirementTests() {
  for (auto bound : {0u, 129u}) {
    m::Limits limits; limits.candidates = bound; m::Census invalid(limits); assert(invalid.poisoned());
  }
  for (unsigned field = 0; field < 4; ++field) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp, 1, true);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    h.next = 0; assert(census.Predicate(dt, PredicateInput(h, 0, 1)));
    auto ret = Returned(d);
    if (field == 0) ret.sp -= 16;
    if (field == 1) ret.lr ^= 4;
    if (field == 2) ret.child_register ^= 4;
    if (field == 3) ret.saved_r31 ^= 4;
    assert(!census.FinishDispatch(dt, ret)); Finish(census, t, c);
    assert(!census.record().candidates[0].closed && census.record().missing == 1);
    assert(census.record().identity_loss == 1 && !census.record().CompleteObservation());
  }
  for (bool normal : {false, true}) {
    auto c = Certificate(); m::Census census; auto t = census.Begin(c, fp, 1, true);
    auto d = RegisterDispatch(c); auto dt = census.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
    h.next = 0; assert(census.Predicate(dt, PredicateInput(h, 0, 1)));
    auto ret = Returned(d); ret.normal = normal; assert(census.FinishDispatch(dt, ret)); Finish(census, t, c);
    assert(census.record().candidates[0].closed == normal);
    assert(census.record().CompleteObservation() == normal);
    assert(census.record().missing == !normal);
  }
  auto c = Certificate(); m::Census cap; auto t = cap.Begin(c, fp, 1, true);
  auto d = RegisterDispatch(c); auto dt = cap.BeginRegisterDispatch(t, d); auto h = RegisterHandler(d);
  h.next = h.handler;
  for (unsigned i = 0; i < 128; ++i) assert(cap.Predicate(dt, PredicateInput(h, 0, 1)));
  assert(!cap.Predicate(dt, PredicateInput(h, 0, 1)));
  assert(cap.FinishDispatch(dt, Returned(d))); Finish(cap, t, c);
  assert(cap.record().candidate_stored == 128 && cap.record().candidate_entries == 129);
  assert(cap.record().candidate_lost == 1 && cap.record().lost == 1 && !cap.record().CompleteObservation());
  assert(!cap.Predicate(dt, PredicateInput(h)));
  m::Census nested; t = nested.Begin(c, fp, 1, true); dt = nested.BeginRegisterDispatch(t, d);
  h.target = 0x82238208; auto ht = Admitted(nested, dt, h);
  auto nd = NestedEntry(c, h); auto nt = nested.BeginNestedRegisterDispatch(ht, nd); assert(nt);
  auto nh = NestedHandler(nd); nh.next = 0; auto nht = Admitted(nested, nt, nh);
  assert(nested.ReturnHandler(nht, Returned(nh))); assert(nested.FinishNestedDispatch(nt, Returned(nd)));
  assert(nested.record().pending_handler == ht && !nested.record().pending_candidate);
  assert(nested.ReturnHandler(ht, Returned(h)));
  h.next = 0; assert(nested.Predicate(dt, PredicateInput(h, 0, 1)));
  assert(nested.FinishDispatch(dt, Returned(d))); Finish(nested, t, c);
  assert(nested.record().CompleteObservation() && nested.record().RawMatches());
  assert(nested.record().candidates[0].token.dispatch.ordinal == 1);
  assert(nested.record().candidates[1].token.dispatch.ordinal == 2);
  assert(nested.record().candidates[2].token.dispatch.ordinal == 1);
  assert(nested.record().dispatches[0].last_candidate == 3);
  for (unsigned mode = 0; mode < 3; ++mode) {
    m::Census interrupted; t = interrupted.Begin(c, fp, 1, true); dt = interrupted.BeginRegisterDispatch(t, d);
    h.target = 0x82238208; ht = Admitted(interrupted, dt, h);
    nd = NestedEntry(c, h); nt = interrupted.BeginNestedRegisterDispatch(ht, nd); assert(nt);
    nh = NestedHandler(nd); nh.next = 0;
    assert(interrupted.Predicate(nt, PredicateInput(nh, 0, 1)));
    if (mode == 0) assert(interrupted.AbandonDispatch(nt));
    else {
      auto ret = Returned(nd);
      if (mode == 1) ret.normal = false;
      if (mode == 2) ret.sp -= 16;
      assert(interrupted.FinishNestedDispatch(nt, ret) == (mode != 2));
    }
    assert(!interrupted.record().candidates[1].closed && !interrupted.record().pending_candidate);
    assert(interrupted.record().pending_handler == ht);
    assert(interrupted.ReturnHandler(ht, Returned(h))); assert(interrupted.FinishDispatch(dt, Returned(d)));
    Finish(interrupted, t, c); assert(!interrupted.record().CompleteObservation());
    assert(interrupted.record().missing >= 1);
  }
}
} // namespace
int main() {
  IdentityAndBudgetTests(); EmptySelectedAndBothPathsTests(); RawMismatchAndWrapTests();
  MissingWrongAndLateTests(); DispatchValueOnlyTests();
  RegisterDispatchAndHandlerTests(); RegisterGeometryAndLifecycleTests(); RegisterLimitsAndLateTests();
  NestedCertifiedRouteTests(); NestedWrongAncestryAndGeometryTests();
  NestedRestorationAndRetirementTests(); NestedDepthBoundTests();
  PredicateCoverageTests(); PredicateMissingAndRawTests(); PredicateBoundsNestedAndRetirementTests();
}
