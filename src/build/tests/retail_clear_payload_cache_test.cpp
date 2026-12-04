#include "retail_clear_payload_cache.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <type_traits>

namespace {
using Cache = thps8::native_render::RetailClearPayloadCache;
using Key = Cache::Key;
using Handle = Cache::Handle;
using Snapshot = Cache::Snapshot;
static_assert(std::is_trivially_copyable_v<Cache>);
static_assert(sizeof(Cache) <= 32768);

void Check(bool value) {
  if (!value) { std::cerr << "retail clear payload cache assertion failed\n"; std::abort(); }
}
std::array<uint64_t, Cache::kCapacity> Sequences(uint64_t value) {
  std::array<uint64_t, Cache::kCapacity> result{};
  result.fill(value);
  return result;
}
std::array<uint8_t, Cache::kPayloadBytes> Bytes(uint8_t value) {
  std::array<uint8_t, Cache::kPayloadBytes> result{};
  result.fill(value);
  return result;
}
struct Fixture {
  Cache cache;
  Key key{1, 0x1000, 0x1003, 0x10000056};
  Handle handle;
  Fixture() { Check(cache.BindBuffer(1)); handle = cache.Register(key); Check(handle.registration); }
  void Upload(uint64_t serial, uint8_t value, uint64_t sequence) {
    auto bytes = Bytes(value);
    Check(cache.BeginUpload(serial));
    Check(cache.ObserveCopiedBytes(key.base, bytes.data(), bytes.size()));
    Check(cache.FinishUpload(true, Sequences(sequence)));
  }
  bool Read(uint64_t draw_serial, uint64_t page_sequence, Snapshot& out) {
    const auto draw = cache.BeginDraw(draw_serial);
    const bool ok = cache.ReadCurrent(draw, handle, key, page_sequence, &out);
    Check(cache.EndDraw(draw));
    return ok;
  }
};

void CurrentDrawIsNotUploadIdentity() {
  Fixture f;
  Snapshot out{};
  out.upload_serial = 999;
  Check(!f.Read(1, 3, out));
  Check(out.upload_serial == 0 && out.current_draw.serial == 0);
  f.Upload(7, 0x42, 19);
  Check(f.Read(2, 19, out));
  Check(out.upload_serial == 7 && out.current_draw.serial == 2);
  Check(out.registration == f.handle && out.key == f.key && out.bytes == Bytes(0x42));
  out.bytes[0] = 0;
  Check(f.cache.Register(f.key) == f.handle);  // Must not rearm/discard capture.
  Check(f.Read(3, 19, out));
  Check(out.bytes == Bytes(0x42) && out.upload_serial == 7 && out.current_draw.serial == 3);
  auto draw = f.cache.BeginDraw(4);
  Check(!f.cache.ReadCurrent({1, 3}, f.handle, f.key, 19, &out));
  Check(f.cache.ReadCurrent(draw, f.handle, f.key, 19, &out));
  Check(f.cache.ReadCurrent(draw, f.handle, f.key, 19, &out)); // Query then issue recheck.
  Check(f.cache.EndDraw(draw));
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 19, &out));
  Check(!f.cache.BeginDraw(4).serial);
  Check(!f.cache.BeginDraw(0).serial);
}

void OverlapCoverageAndFailure() {
  Fixture f;
  auto a = Bytes(1), b = Bytes(2);
  Check(f.cache.BeginUpload(1));
  Check(f.cache.ObserveCopiedBytes(f.key.base, a.data(), 40));
  Check(f.cache.ObserveCopiedBytes(f.key.base + 40, a.data() + 40, 44));
  Check(f.cache.ObserveCopiedBytes(f.key.base + 10, b.data(), 10));
  Check(f.cache.FinishUpload(true, Sequences(10)));
  Snapshot out;
  Check(f.Read(1, 10, out));
  for (uint32_t i = 0; i < 84; ++i) Check(out.bytes[i] == (i >= 10 && i < 20 ? 2 : 1));
  Check(f.cache.BeginUpload(2));
  Check(f.cache.ObserveCopiedBytes(f.key.base, b.data(), 83));
  Check(f.cache.FinishUpload(true, Sequences(11)));
  Check(!f.Read(2, 11, out)); // Cannot retain the missing byte from older upload.
  f.Upload(3, 3, 12);
  Check(f.cache.BeginUpload(4));
  Check(f.cache.ObserveCopiedBytes(f.key.base, a.data(), 84));
  Check(!f.cache.FinishUpload(false, Sequences(13)));
  Check(!f.Read(3, 13, out));
  f.Upload(5, 4, 14);
  Check(f.cache.BeginUpload(6));
  Check(f.cache.ObserveCopiedBytes(0x9000, a.data(), 84));
  Check(!f.cache.FinishUpload(false, Sequences(15)));
  Check(f.Read(4, 14, out)); // An unrelated failed upload does not alter this window.
  Check(out.upload_serial == 5);
  std::array<uint8_t, 256> interior{};
  for (uint32_t i = 0; i < interior.size(); ++i) interior[i] = uint8_t(i);
  Check(f.cache.BeginUpload(7));
  Check(f.cache.ObserveCopiedBytes(f.key.base - 8, interior.data(), interior.size()));
  Check(f.cache.FinishUpload(true, Sequences(16)));
  Check(f.Read(5, 16, out));
  for (uint32_t i = 0; i < 84; ++i) Check(out.bytes[i] == i + 8);
}

void IdentitiesAndPageChangesFailClosed() {
  Fixture f;
  f.Upload(1, 1, 5);
  Snapshot out;
  Check(!f.Read(1, 6, out));
  Check(!f.Read(2, 5, out)); // A sequence mismatch permanently retires publication.
  f.Upload(2, 2, 7);
  auto draw = f.cache.BeginDraw(3);
  auto wrong = f.key;
  ++wrong.descriptor_1;
  Check(!f.cache.ReadCurrent(draw, f.handle, wrong, 7, &out));
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 7, &out));
  Check(f.cache.EndDraw(draw));
  f.Upload(3, 3, 8);
  Check(!f.Read(4, 0, out));
  f.Upload(4, 4, 9);
  f.cache.Clear();
  Check(!f.Read(5, 9, out));
  const auto new_handle = f.cache.Register(f.key);
  Check(new_handle.registration > f.handle.registration);
  Check(f.cache.BindBuffer(2));
  Check(!f.cache.Register(f.key).registration);
  f.key.buffer_generation = 2;
  f.handle = f.cache.Register(f.key);
  f.Upload(1, 5, 1);
  Check(f.Read(1, 1, out));
  Check(out.key.buffer_generation == 2);
  Check(!f.cache.BindBuffer(2)); // Same/recycled generation invalidates, not resets identity.
  Check(!f.cache.Register(f.key).registration);
  Check(f.cache.BindBuffer(3));
}

void EvictionAndRegistrationDiscipline() {
  Fixture f;
  f.Upload(1, 1, 1);
  const Handle stale = f.handle;
  for (uint32_t i = 1; i <= Cache::kCapacity; ++i) {
    Key key{1, 0x1000 + i * 0x100, i, i + 1};
    Check(f.cache.Register(key).registration);
  }
  Key occupant;
  Handle current;
  Check(f.cache.Window(stale.slot, &occupant, &current));
  Check(current.registration != stale.registration);
  auto bytes = Bytes(7);
  Check(f.cache.BeginUpload(2));
  Check(!f.cache.Register(f.key).registration); // No late registration into an active upload.
  Check(f.cache.ObserveCopiedBytes(occupant.base, bytes.data(), bytes.size()));
  Check(f.cache.FinishUpload(true, Sequences(2)));
  auto draw = f.cache.BeginDraw(1);
  Snapshot out;
  Check(!f.cache.ReadCurrent(draw, stale, f.key, 2, &out));
  Check(f.cache.ReadCurrent(draw, current, occupant, 2, &out));
  Check(f.cache.EndDraw(draw));
  Check(!f.cache.Register({1, Cache::kBufferBytes - 83, 0, 0}).registration);
  Check(f.cache.Register({1, Cache::kBufferBytes - 84, 0, 0}).registration);
  Check(!f.cache.Window(64, &occupant, &current));
  Check(!current.registration && !occupant.buffer_generation);
}

void MalformedAndExhaustedTransactions() {
  Fixture f;
  Snapshot out;
  f.Upload(1, 1, 1);
  Check(f.cache.BeginUpload(2));
  Check(!f.cache.BeginUpload(3));
  Check(!f.Read(1, 1, out));
  f.Upload(4, 4, 4);
  Check(f.cache.BeginUpload(5));
  Check(!f.cache.ObserveCopiedBytes(f.key.base, nullptr, 1));
  Check(!f.cache.FinishUpload(true, Sequences(5)));
  Check(!f.Read(2, 4, out));
  f.Upload(6, 6, 6);
  Check(!f.cache.BeginUpload(6));
  Check(!f.Read(3, 6, out));
  Check(f.cache.BeginUpload(7));
  auto bytes = Bytes(7);
  Check(!f.cache.ObserveCopiedBytes(Cache::kBufferBytes, bytes.data(), 1));
  f.Upload(std::numeric_limits<uint64_t>::max(), 8, 8);
  Check(f.Read(std::numeric_limits<uint64_t>::max(), 8, out));
  Check(!f.cache.BeginUpload(0));
  Check(!f.cache.BeginDraw(0).serial);
  Check(!f.cache.BeginUpload(1));
  Check(!f.cache.BeginDraw(1).serial);
  f.cache.InvalidateBuffer();
  Check(f.cache.BindBuffer(2));
  Check(!f.cache.BindBuffer(1));
}

void IndependentWindowsAndSequenceIdentity() {
  Fixture f;
  Key second{1, f.key.base + 40, 0x2003, 0x10000056};
  const auto second_handle = f.cache.Register(second);
  Check(second_handle.registration);
  std::array<uint8_t, 124> bytes{};
  for (uint32_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i);
  Check(f.cache.BeginUpload(1));
  Check(f.cache.ObserveCopiedBytes(f.key.base, bytes.data(), bytes.size()));
  auto sequences = Sequences(0);
  sequences[f.handle.slot] = 101;
  sequences[second_handle.slot] = 202;
  Check(f.cache.FinishUpload(true, sequences));
  auto draw = f.cache.BeginDraw(1);
  Snapshot out;
  Check(f.cache.ReadCurrent(draw, f.handle, f.key, 101, &out));
  for (uint32_t i = 0; i < 84; ++i) Check(out.bytes[i] == i);
  Check(f.cache.ReadCurrent(draw, second_handle, second, 202, &out));
  for (uint32_t i = 0; i < 84; ++i) Check(out.bytes[i] == i + 40);
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 202, &out));
  Check(f.cache.ReadCurrent(draw, second_handle, second, 202, &out));
  Check(f.cache.EndDraw(draw));

  // A zero sequence prevents only its own complete window from publishing.
  Check(f.cache.BeginUpload(2));
  Check(f.cache.ObserveCopiedBytes(f.key.base, bytes.data(), bytes.size()));
  sequences[f.handle.slot] = 0;
  sequences[second_handle.slot] = 203;
  Check(f.cache.FinishUpload(true, sequences));
  draw = f.cache.BeginDraw(2);
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 101, &out));
  Check(f.cache.ReadCurrent(draw, second_handle, second, 203, &out));
  Check(f.cache.EndDraw(draw));
}

void DrawMisuseAndBufferRecreation() {
  Fixture f;
  f.Upload(1, 3, 11);
  const auto first_draw = f.cache.BeginDraw(1);
  Check(!f.cache.BeginDraw(2).serial); // Nested admission retires outer token.
  Snapshot out;
  Check(!f.cache.ReadCurrent(first_draw, f.handle, f.key, 11, &out));
  Check(!f.cache.EndDraw(first_draw));
  auto draw = f.cache.BeginDraw(3);
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 11, nullptr));
  Check(f.cache.ReadCurrent(draw, f.handle, f.key, 11, &out));
  Check(!f.cache.EndDraw({1,999})); // Wrong end also retires the active token.
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 11, &out));
  const auto old_handle = f.handle;
  const auto old_key = f.key;
  Check(f.cache.BindBuffer(2));
  f.key.buffer_generation = 2;
  f.handle = f.cache.Register(f.key);
  f.Upload(1, 7, 1);
  draw = f.cache.BeginDraw(1);
  Check(!f.cache.ReadCurrent(draw, old_handle, old_key, 1, &out));
  Check(f.cache.ReadCurrent(draw, f.handle, f.key, 1, &out));
  Check(out.bytes == Bytes(7) && out.current_draw.buffer_generation == 2);
  Check(f.cache.EndDraw(draw));
}

void EmptyAndInvalidUploadDiscipline() {
  Fixture f;
  f.Upload(1, 5, 9);
  Check(f.cache.BeginUpload(2));
  Check(f.cache.ObserveCopiedBytes(Cache::kBufferBytes, nullptr, 0));
  Check(f.cache.FinishUpload(true, Sequences(0)));
  Snapshot out;
  Check(f.Read(1, 9, out)); // An empty upload cannot relabel the older witness.
  Check(out.upload_serial == 1 && out.page_write_sequence == 9);
  Check(f.cache.BeginUpload(3));
  auto draw = f.cache.BeginDraw(2);
  Check(!f.cache.ReadCurrent(draw, f.handle, f.key, 9, &out));
  Check(f.cache.EndDraw(draw));
  const auto* wrapped = reinterpret_cast<const uint8_t*>(
      std::numeric_limits<uintptr_t>::max() - 3);
  Check(!f.cache.ObserveCopiedBytes(f.key.base, wrapped, 84));
  Check(!f.cache.FinishUpload(true, Sequences(9)));
  Check(!f.Read(3, 9, out));
  f.Upload(4, 6, 10);
  Check(!f.cache.ObserveCopiedBytes(f.key.base, nullptr, 0)); // No active transaction.
  Check(!f.Read(4, 10, out));
  Key key;
  Handle handle;
  Check(!f.cache.Window(0, nullptr, &handle));
  Check(!handle.registration);
  Check(!f.cache.Window(0, &key, nullptr));
  Check(!key.buffer_generation);
}
}  // namespace

int main() {
  CurrentDrawIsNotUploadIdentity();
  OverlapCoverageAndFailure();
  IdentitiesAndPageChangesFailClosed();
  EvictionAndRegistrationDiscipline();
  MalformedAndExhaustedTransactions();
  IndependentWindowsAndSequenceIdentity();
  DrawMisuseAndBufferRecreation();
  EmptyAndInvalidUploadDiscipline();
  std::cout << "retail clear payload cache tests passed\n";
}
