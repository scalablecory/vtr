// A provided-buffer ring (IORING_REGISTER_PBUF_RING, Linux 5.19): receive buffers the
// kernel picks at the moment data arrives, so a receive posted on an idle connection holds
// no memory (decision 0053).
//
// The ring registers `entries` slots with the kernel under its group id (16 bytes each, the
// most buffers it can hold) and takes buffers from a buffer_pool as receives need them, not
// up front. A receive submitted with IOSQE_BUFFER_SELECT on that group completes with the
// id of the buffer it filled (IORING_CQE_F_BUFFER); take() turns that buffer into a lease
// for the reader.
//
// How many buffers it holds (the growth policy):
// - Made, it takes `spare` buffers from the pool and puts them in the kernel's ring.
// - When a take leaves fewer than `spare` in the kernel's ring, it takes one more from the
//   pool, so the next receive finds one.
// - A receive that finds the ring empty anyway (ENOBUFS, a burst) takes one more from the
//   pool and is submitted again; only when the pool gives none, or every slot holds a
//   buffer, does its stream wait here (buffer_waiter), to be told when a buffer comes back.
// - A lease's release puts its buffer back into the kernel's ring, under the same id, while
//   the ring holds fewer than twice `spare` or a stream waits; otherwise it goes back to the
//   pool. So an idle ring holds at most twice `spare` buffers, whatever it held at its peak,
//   and a steady load takes nothing from the pool per receive.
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
  // Slots registered with the kernel, the most buffers the ring holds at once (in the
  // kernel's ring or with readers): a power of two up to max_entries. Bounds the receives
  // that can hold data no reader has taken yet. Buffers come from the pool on demand.
  std::uint32_t entries = 64;
  // Buffers kept in the kernel's ring ahead of receives: taken when made, and topped up
  // from the pool as receives take them. At most entries; 0 takes every buffer at the
  // receive that finds the ring empty (a second submission each).
  std::uint32_t spare = 2;
  // Bytes left before the received data in each buffer (lease::headroom), for a reader
  // that carries a partial token in front of the next buffer's data.
  std::uint32_t headroom = 0;

  static constexpr std::uint32_t max_entries = 32768; // the kernel's limit
  // entries a power of two within max_entries, spare within entries (the pool's buffer
  // size against the headroom is checked when the ring is made).
  [[nodiscard]] bool valid() const noexcept {
    return entries != 0 && entries <= max_entries && (entries & (entries - 1)) == 0 &&
           spare <= entries;
  }
};

// What a buffer_ring counted; only the ring writes them.
struct buffer_ring_stats {
  std::uint64_t taken = 0;     // buffers the kernel filled, handed to readers
  std::uint64_t recycled = 0;  // buffers a reader released, put back into the kernel's ring
  std::uint64_t waits = 0;     // receives that found the ring empty and the pool dry, and waited
  std::uint64_t acquired = 0;  // buffers taken from the pool (made, topped up, grown)
  std::uint64_t returned = 0;  // buffers a reader released, given back to the pool
  std::uint64_t published = 0; // buffers put into the kernel's ring (acquired or recycled)
  std::uint32_t out = 0;       // buffers readers hold now
  std::uint32_t ready = 0;     // buffers in the kernel's ring now (no receive took them yet)
};

// A stream waiting for a buffer (its receive found the ring empty). `retry` runs when a
// buffer comes back, from the lease's release (so it may not resume a coroutine).
struct buffer_waiter : list_hook {
  void (*retry)(buffer_waiter* self) noexcept = nullptr;
};

// The provided-buffer ring (the header comment).
class buffer_ring {
public:
  // Registers cfg.entries slots on `owner` (initialized, and outliving this) and takes
  // cfg.spare buffers from `source` (which must outlive the ring).
  // Throws: invalid_argument (invalid_argument) for an invalid config or source buffers no
  // larger than the headroom, (unsupported) on a kernel without buffer rings; out_of_space
  // (no_buffer_space) when `source` cannot give cfg.spare buffers; state_conflict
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
  // The pool the buffers come from (a stream's buffers(): where writes are best sent from).
  [[nodiscard]] vtr::buffer_pool& source() const noexcept { return *source_; }
  [[nodiscard]] const buffer_ring_stats& stats() const noexcept { return stats_; }
  // Buffers taken from the pool now: in the kernel's ring or with readers.
  [[nodiscard]] std::uint32_t held() const noexcept { return stats_.ready + stats_.out; }

  // For the streams: the buffer `id` the kernel filled with `size` bytes (from the CQE's
  // flags and result), as a lease whose release puts it back into the ring or the pool.
  // Tops the kernel's ring up to spare from the pool.
  vtr::lease take(std::uint16_t id, std::uint32_t size) noexcept;
  // For the streams: a receive of `waiter` completed with ENOBUFS. `seen` is
  // stats().published when it was submitted. False when the ring may hold a buffer now (one
  // was put in since, or the pool gave one here): submit it again. True when it waits: its
  // retry runs once, when a buffer comes back. Unlink it with stop_waiting.
  [[nodiscard]] bool wait_for_buffer(buffer_waiter& waiter, std::uint64_t seen) noexcept;
  // For the streams: `waiter`'s retry runs once, at the next buffer a reader releases (an
  // event to end an operation from when none other can be had).
  void wait_for_release(buffer_waiter& waiter) noexcept {
    if (!waiter.linked())
      waiters_.push_back(waiter);
  }
  static void stop_waiting(buffer_waiter& waiter) noexcept {
    if (waiter.linked())
      intrusive_list<buffer_waiter>::erase(waiter);
  }

  // For selected_buffer_ring only, after construction with spare=0. Sets the
  // validated requested refill target; exhaustion leaves an empty/partial ring.
  void configure_selected_spare(std::uint32_t spare) noexcept;
  // For selected_buffer_ring's queued source publication observer only. Attempts
  // refill and retries a bounded snapshot, including terminal slot-starved waits.
  // Retry callbacks submit native events and never resume coroutines inline.
  void recover_source() noexcept;
  // For selected_buffer_ring's event source only. Inspect a bounded waiter snapshot
  // when a native operation slot and SQE are usable. The callback relinks a waiter
  // that cannot proceed, and returns true only after submitting native work.
  bool recover_capacity(bool (*retry)(buffer_ring&, buffer_waiter*) noexcept) noexcept;

private:
  // One buffer id: its storage as the pool lent it (null while the id holds no buffer).
  struct entry {
    buffer_ring* owner = nullptr;
    std::byte* storage = nullptr;
    vtr::release_fn release = nullptr; // the pool's
    void* ctx = nullptr;               // the pool's
    std::uint32_t capacity = 0;
    std::uint16_t id = 0;
    std::uint16_t next_free = 0; // the next id on the free list, while storage is null
  };
  static constexpr std::uint32_t chunk_entries = 64; // ids per block of entries
  static constexpr std::uint16_t no_id = 0xFFFF;     // the free list's end (past max_entries)

  static void recycle(void* ctx, std::byte* storage) noexcept;
  entry& at(std::uint32_t id) const noexcept {
    return chunks_[id / chunk_entries][id % chunk_entries];
  }
  // Takes a buffer from the pool under a free id and publishes it. False when the pool
  // gives none, every id holds a buffer, or a block of entries cannot be allocated.
  bool grow() noexcept;
  // Adds buffer `id` at the ring's tail and publishes it to the kernel.
  void publish(std::uint16_t id) noexcept;
  void unwind() noexcept; // releases what the constructor took

  ring* ring_;
  vtr::buffer_pool* source_;
  buffer_ring_config cfg_;
  ::io_uring_buf_ring* shared_ = nullptr; // the ring the kernel reads (mmapped), tail inside
  std::size_t shared_size_ = 0;
  entry** chunks_ = nullptr;       // entries / chunk_entries blocks (rounded up; new[]), each
                                   // allocated when its first id is
  std::uint32_t minted_ = 0;       // ids given an entry so far: [0, minted_)
  std::uint16_t free_ids_ = no_id; // minted ids holding no buffer, linked by next_free
  std::uint16_t tail_ = 0;         // the next ring index to fill (wraps at entries)
  bool registered_ = false;
  intrusive_list<buffer_waiter> waiters_; // streams whose receive found the ring empty
  buffer_ring_stats stats_{};
};

} // namespace vtr::uring
