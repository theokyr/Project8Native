// The title's raw-deflate inflate (sub_821E5410), natively: zlib's raw inflate, plus the guards that make its output the title's.
//
// The title's inflate is gzip 1.2.4's inflate.c adapted to memory buffers (engine-render-hook-scoping section 36): a pooled 0x24440-byte
// state with a 32 KB window at +0x14440, an 8 KB bump area for the Huffman tables (1,024 eight-byte hufts at +0x12440, offset at +0x1243C,
// no capacity check) whose frees go through a 128-record FIFO at +0x12028, and laxer header checks than zlib (no HLIT > 286 / HDIST > 30
// test, huft_build's result ignored for the literal and distance codes, a code-16 repeat at the first length repeats 0, distances past the
// output read the pooled window). On a stream zlib accepts those laxities never fire, so the title's output is the standard one, except:
//   - a block whose literal + distance tables need more than 1,024 hufts (the title writes them over its own window), or more than 128
//     tables at once (its free FIFO wraps and the table offset drifts). Inflate() computes gzip's table sizes per block (HuftSize, the
//     title's huft_build sizing loop including its `while (++j < z)` over-allocation) and refuses such a stream.
// Everything Inflate() refuses goes to the title's own function. The guest-memory rules (in-place source, overlap) live in the hook.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace thps::native_inflate {

enum class Status : std::uint8_t {
  kOk = 0,
  kZlib,          // zlib rejected the stream or it ran past the source length
  kHeader,        // our block-header scan failed (a header zlib would reject too)
  kHuftSpace,     // a block's literal + distance hufts exceed the title's 8 KB area
  kHuftRecords,   // more than 128 tables outstanding in a block
  kTooLarge,      // output past kMaxOutput
  kInPlaceCopy,   // in place: the title's copy of the unread source tail could exceed its 0x12000-byte buffer (or the source end)
  kCount
};
const char* StatusName(Status s);

// The title's state, for the guards (offsets from the pooled state's base).
constexpr std::uint32_t kHuftAreaBytes = 0x2000;     // +0x12440 .. the window at +0x14440
constexpr std::uint32_t kHuftRecords = 128;          // the free FIFO at +0x12028
constexpr std::uint32_t kInPlaceCopyBytes = 0x12000; // +0x20 .. +0x12020: where the title copies an in-place source's unread tail
constexpr std::size_t kMaxOutput = 256u << 20;

struct Result {
  Status status = Status::kOk;
  std::uint32_t out_bytes = 0;
  std::uint32_t in_bytes = 0;      // compressed bytes zlib consumed
  std::uint32_t blocks = 0;
  std::uint32_t peak_huft_bytes = 0;
};

// A per-thread output buffer: grown, never shrunk, never zeroed.
struct Output {
  std::unique_ptr<std::uint8_t[]> data;
  std::size_t capacity = 0;
};

// gzip 1.2.4 huft_build's allocation for one code (lengths[0..n), root `bits`): hufts (each table's entries + its link header) and
// tables. false: an over-subscribed code (huft_build returns 2 before allocating).
bool HuftSize(const std::uint8_t* lengths, unsigned n, unsigned bits, std::uint32_t& entries, std::uint32_t& tables);

// Raw-deflate inflate of src[0..src_len) into out (sized from size_hint, grown as needed). huft_trace, when given, receives the title's
// table offset (bytes) after each huft_build call it would make, in order: fixed block [lit, lit+dist], dynamic [bit-length, lit,
// lit+dist]; the check mode compares it with the guest's.
// in_place_gap: src - dst when the title's in-place test holds (src within [dst, dst + dst_size]), else -1. Then the title's flush
// (sub_821E3DC8, at every 32 KB of output and at the end) copies the unread source tail, src_len - inptr bytes, into its state the first
// time dst + out > src + inptr; Inflate() stops zlib at every 32 KB boundary, bounds the title's inptr there by zlib's exact bit position
// (inptr is that position's byte plus the title's 0-3 bytes of lookahead) and refuses (kInPlaceCopy) when a copy that could happen could
// exceed kInPlaceCopyBytes or reach past src_len.
Result Inflate(const std::uint8_t* src, std::size_t src_len, std::size_t size_hint, Output& out,
               std::vector<std::uint32_t>* huft_trace = nullptr, std::int64_t in_place_gap = -1);

}  // namespace thps::native_inflate
