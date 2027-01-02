// What a connection received and nobody has read: `receive_buffer`, a list of buffers from a
// pool, taken when bytes come and given back when they are read. Included by
// <vtr/tcp/tcp.hpp>, which names the ABI namespace it lives in; the bodies are in
// src/receive_buffer.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/tcp/detail/seq.hpp>

#ifndef VTR_TCP_ABI
#error "include <vtr/tcp/tcp.hpp>, not this header"
#endif

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// The bytes in order that wait for a reader, and behind gaps the ranges that came early.
//
// Each buffer is for a stretch of sequence numbers, and the stretches follow each other on one
// grid. So a byte has one place whenever it comes, a gap that closes moves nothing, and single
// bytes, one in each buffer's stretch, take no more buffers than the same stretch full of data.
// A quiet connection holds none. gather() alone puts a buffer across the grid, before all others:
// the next one then begins with bytes that were read from there.
//
// No call walks the list, but through the buffers of the bytes that it was given: the last
// buffer of the bytes in order and of each range is known.
class receive_buffer {
public:
  struct block; // a buffer: this head, then its bytes
  // Bytes [begin, end) behind a gap, and the buffer with the last of them.
  struct range {
    seq begin, end;
    block* last;
  };
  static constexpr unsigned max_ranges = 4;

  receive_buffer() noexcept = default;
  receive_buffer(const receive_buffer&) = delete;
  receive_buffer& operator=(const receive_buffer&) = delete;
  ~receive_buffer() { clear(); }

  // Where the buffers come from: it outlives this. Once, before anything else.
  void take_from(buffer_pool& pool) noexcept;
  // The number of the first byte that will come.
  void start(seq first) noexcept { begin_ = first; }

  [[nodiscard]] seq begin() const noexcept { return begin_; } // of the next byte to read
  [[nodiscard]] seq end() const noexcept { return begin_ + size_; }
  [[nodiscard]] std::uint32_t size() const noexcept { return size_; } // in order
  // Nothing lies here, behind a gap neither: no buffer is held.
  [[nodiscard]] bool empty() const noexcept { return size_ == 0 && range_count_ == 0; }
  // Least recently updated first: the last holds the latest segment (RFC 2018 4).
  [[nodiscard]] std::span<const range> ranges() const noexcept { return {ranges_, range_count_}; }

  // The next bytes in order, `bytes` of them, went somewhere else. Only when empty().
  void pass(std::uint32_t bytes) noexcept { begin_ += bytes; }
  // The next bytes in order. What lay behind a gap that they close follows them.
  void append(std::span<const std::byte> d) noexcept;
  // Bytes from `at` on, which is past end(). When the set of ranges is full, those nearest
  // end() are kept, which are read first, and the farthest is forgotten; or `d` is, if that is
  // the farthest, or if `keeps_all`. False: something was forgotten.
  bool put(seq at, std::span<const std::byte> d, bool keeps_all) noexcept;
  std::size_t read(std::span<std::byte> out) noexcept;

  // To look at the bytes where they lie (io::receive_stream). The first of them that lie
  // together: they stay there, whatever comes, until consume(), take(), gather(), settle(), read()
  // or clear().
  [[nodiscard]] std::span<const std::byte> first() const noexcept;
  // Has more than `beyond` bytes lie together, or all that there are: what is missing behind
  // first() is copied to it, or both to a buffer in front of the others, which has room for as
  // many again. So no byte is copied more than twice or so for a reader who waits for a message
  // that grows, or looks so far ahead each time and consumes little.
  void gather(std::uint32_t beyond) noexcept;
  // What lies here waits for a rest that may never come. When it is little it moves to pages, with
  // room for as much again, and holds no buffer of the pool: if those pages are half of one at
  // most, and nothing lies behind a gap. Called again after each segment, it moves what has
  // doubled since, so no byte is copied more than twice or so.
  void settle() noexcept;
  // The first bytes of first(), which has as many, were used.
  void consume(std::uint32_t bytes) noexcept;
  // The same, and they go on as a lease, which holds their buffer and may outlive this.
  [[nodiscard]] lease take(std::uint32_t bytes) noexcept;
  // Every buffer goes back; what was not read is gone.
  void clear() noexcept;

private:
  [[nodiscard]] std::uint32_t stretch() const noexcept; // bytes in a buffer
  [[nodiscard]] block* make(seq start, block* next) noexcept;
  [[nodiscard]] static std::size_t in_pages(std::uint32_t bytes) noexcept;
  [[nodiscard]] static block* make_large(seq start, block* next, std::uint32_t bytes) noexcept;
  static void give_back(block* b) noexcept;
  void skip(std::uint32_t bytes) noexcept;
  [[nodiscard]] block* block_for(block* before, seq at) noexcept;
  [[nodiscard]] block* nearest(seq at) const noexcept;
  block* write(seq at, std::span<const std::byte> d) noexcept;
  void erase(unsigned i) noexcept;
  void join() noexcept;
  void forget_farthest(unsigned far) noexcept;

  buffer_pool* pool_ = nullptr;
  block* head_ = nullptr; // the first buffer, in the order of the numbers
  block* tail_ = nullptr; // the one with the last byte in order; null when size_ is 0
  seq begin_{};
  std::uint32_t size_ = 0;
  range ranges_[max_ranges]{}; // apart from each other and from the bytes in order
  unsigned range_count_ = 0;
};

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
