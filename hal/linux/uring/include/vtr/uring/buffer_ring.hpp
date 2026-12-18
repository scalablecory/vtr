// A provided-buffer ring (IORING_REGISTER_PBUF_RING, Linux 5.19): receive buffers the
// kernel picks at the moment data arrives, so a receive posted on an idle connection holds
// no memory (decision 0053).
//
// The ring takes `entries` buffers from a buffer_pool when it is made and registers them
// with the kernel under its group id. A receive submitted with IOSQE_BUFFER_SELECT on that
// group completes with the id of the buffer it filled (IORING_CQE_F_BUFFER); take() turns
// that buffer into a lease for the reader. The refill policy is "recycle on release": the
// lease's release function puts the buffer back into the kernel's ring, under the same id,
// the moment the reader drops it, so the ring holds every buffer no reader holds and never
// touches the pool again. A receive that finds the ring empty completes with ENOBUFS; its
// stream then waits here (buffer_waiter) and is told when a buffer comes back.
//
// Single-threaded, as the ring. The ring must outlive the buffer ring, and the buffer ring
// every lease it handed out and every operation that selects from it: destroy it after
// the streams over it are closed and their operations have ended (it panics when a lease
// is still out). Sources: io_uring_register(2) (IORING_REGISTER_PBUF_RING),
// io_uring_setup_buf_ring(3), the kernel's io_uring/kbuf.c.
#pragma once

#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/ring.hpp>

struct io_uring_buf_ring;

namespace vtr::uring {

// How a buffer_ring is made.
struct buffer_ring_config {
  // The kernel's buffer group id: unique among the ring's buffer rings.
  std::uint16_t group = 0;
  // Buffers in the ring, all taken from the pool at once: a power of two up to
  // max_entries. Bounds the receives that can hold data no reader has taken yet.
  std::uint32_t entries = 64;
  // Bytes left before the received data in each buffer (lease::headroom), for a reader
  // that carries a partial token in front of the next buffer's data.
  std::uint32_t headroom = 0;

  static constexpr std::uint32_t max_entries = 32768; // the kernel's limit
  // A power of two within max_entries (the pool's buffer size against the headroom is
  // checked when the ring is made).
  [[nodiscard]] bool valid() const noexcept {
    return entries != 0 && entries <= max_entries && (entries & (entries - 1)) == 0;
  }
};

// What a buffer_ring counted; only the ring writes them.
struct buffer_ring_stats {
  std::uint64_t taken = 0;    // buffers the kernel filled, handed to readers
  std::uint64_t recycled = 0; // buffers a reader released, put back into the kernel's ring
  std::uint64_t waits = 0;    // receives that found the ring empty (ENOBUFS) and waited
  std::uint32_t out = 0;      // buffers readers hold now
};

// A stream waiting for a buffer (its receive found the ring empty). `retry` runs when a
// buffer comes back, from the lease's release (so it may not resume a coroutine).
struct buffer_waiter : list_hook {
  void (*retry)(buffer_waiter* self) noexcept = nullptr;
};

// The provided-buffer ring (the header comment).
class buffer_ring {
public:
  // Takes cfg.entries buffers from `source` (which must outlive the ring) and registers
  // them on `owner` (initialized, and outliving this).
  // Throws: invalid_argument (invalid_argument) for an invalid config or source buffers no
  // larger than the headroom, (unsupported) on a kernel without buffer rings; out_of_space
  // (no_buffer_space) when `source` cannot give cfg.entries buffers; state_conflict
  // (exists) when the group id is taken on the ring; io_failure for the rest of mmap(2)
  // and io_uring_register(2)'s errors. Nothing is kept when it throws.
  buffer_ring(ring& owner, vtr::buffer_pool& source, buffer_ring_config cfg = {});
  buffer_ring(const buffer_ring&) = delete;
  buffer_ring& operator=(const buffer_ring&) = delete;
  // Unregisters the group and returns the buffers to the pool. Panics while a reader holds
  // one of its leases.
  ~buffer_ring();

  [[nodiscard]] std::uint16_t group() const noexcept { return cfg_.group; }
  [[nodiscard]] ring& owner() const noexcept { return *ring_; }
  // The pool the buffers came from (a stream's buffers(): where writes are best sent from).
  [[nodiscard]] vtr::buffer_pool& source() const noexcept { return *source_; }
  [[nodiscard]] const buffer_ring_stats& stats() const noexcept { return stats_; }

  // For the streams: the buffer `id` the kernel filled with `size` bytes (from the CQE's
  // flags and result), as a lease whose release puts it back into the ring.
  vtr::lease take(std::uint16_t id, std::uint32_t size) noexcept;
  // For the streams: `waiter` waits for a buffer (its receive completed with ENOBUFS); its
  // retry runs once, when one comes back. Unlink it with stop_waiting. `seen` is
  // stats().recycled when the receive was submitted: when a buffer came back since, the
  // ring may hold it already, so it returns false (retry now) instead of waiting.
  [[nodiscard]] bool wait_for_buffer(buffer_waiter& waiter, std::uint64_t seen) noexcept;
  static void stop_waiting(buffer_waiter& waiter) noexcept {
    if (waiter.linked())
      intrusive_list<buffer_waiter>::erase(waiter);
  }

private:
  // One buffer of the ring: its storage as the pool lent it (handed back at destruction).
  struct entry {
    buffer_ring* owner = nullptr;
    std::byte* storage = nullptr;
    vtr::release_fn release = nullptr; // the pool's
    void* ctx = nullptr;               // the pool's
    std::uint32_t capacity = 0;
  };
  static void recycle(void* ctx, std::byte* storage) noexcept;
  // Adds buffer `id` at the ring's tail and publishes it to the kernel.
  void publish(std::uint16_t id) noexcept;
  void unwind() noexcept; // releases what the constructor took

  ring* ring_;
  vtr::buffer_pool* source_;
  buffer_ring_config cfg_;
  ::io_uring_buf_ring* shared_ = nullptr; // the ring the kernel reads (mmapped), tail inside
  std::size_t shared_size_ = 0;
  entry* entries_ = nullptr;          // cfg.entries of them (new[]), indexed by buffer id
  std::uint32_t taken_from_pool_ = 0; // entries_ filled from the pool (the constructor)
  std::uint16_t tail_ = 0;            // the next ring index to fill (wraps at entries)
  bool registered_ = false;
  intrusive_list<buffer_waiter> waiters_; // streams whose receive found the ring empty
  buffer_ring_stats stats_{};
};

} // namespace vtr::uring
