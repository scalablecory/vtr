// A buffer pool that grows by slabs taken from an allocator of the family and gives empty
// ones back (decision 0113 item 7): a buffer_pool (buffer_pool.hpp) with no memory of its
// own until the first try_acquire, so code that takes `buffer_pool&` takes it unchanged.
//
// paged_buffer_pool<A = alloc::pages>:
//   - Slabs: a slab is a run from A holding buffers and nothing else, sized to the stride
//     (the buffer's size rounded to buffer_pool::alignment) so that a small pool holds
//     little: a buffer of at most large_stride shares the smallest power-of-two run of pages
//     that holds slab_buffers of them (a page of 128-byte buffers holds 32, 8 KiB holds four
//     of 2 KiB, 16 KiB four of 4 KiB); a larger buffer is a slab of its own, a run of exactly
//     its stride (the page heap rounds it to a power of two of pages: a 128 KiB buffer costs
//     128 KiB). Each slab's header (its pool, its first buffer, its list links, its free
//     buffers and their count, then one state byte per buffer) is a record from
//     alloc::default_pool, the image's bucketed pool, shared with everything else that
//     allocates from it; so a run holds a whole number of buffers, and a pool keeps no page
//     of records of its own. A record freed on another CPU than the one that took it goes
//     back through default_pool's cross-CPU path (pool.hpp: the owner's inbox).
//   - Leases: each lease's context is its buffer's slab header, so a release checks the
//     pointer against that slab's buffers and the buffer's state byte: a pointer that is not
//     one of the slab's buffers, and a release of a buffer not leased, panic.
//   - Growth: the base pool's free list is the current slab's. When it is empty, the
//     current slab (all leased) goes to the full list and a slab with free buffers becomes
//     current, else a new one is taken from A. A refusal is an empty lease, counted in
//     pool_stats::acquire_failures and slab_stats::refusals (decision 0113 item 1: running
//     out is a value).
//   - The guest: a buffer of another slab that comes back while the current slab has none free
//     goes on the base list, alone, and the next acquire takes it. So a pool that is in use
//     in any order moves no slab from list to list for each buffer. Its slab counts it as
//     leased meanwhile; the next release sends it home first.
//   - Give-back, with one spare (decision 0113, C3): a release into a slab that is not
//     current pushes on that slab's own list; one that empties it gives it back to A when
//     the pool's other free buffers fill a slab, else keeps it as the spare. A release into
//     the current slab gives the spare back once the other free buffers fill a slab. So an
//     idle pool holds at most its current slab and one spare, and their two records.
// A must outlive the pool (a stateful one is passed as alloc::allocator_ref). Single core,
// as buffer_pool. Every lease must be released before the pool is destroyed (asserted); the
// destructor gives every slab back.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr {

// What a paged_buffer_pool took from its allocator and gave back.
struct slab_stats {
  std::size_t slabs = 0;      // slabs held now
  std::size_t taken = 0;      // slabs taken from the allocator since construction
  std::size_t given_back = 0; // slabs given back to it
  std::size_t refusals = 0;   // slab runs A refused, and records default_pool refused
};

namespace detail {
// A slab's record: its 48-byte header and a state byte for each of at most a page's worth of
// the smallest buffers (paged_buffer_pool::slab_count), whatever the pool's stride: one size,
// so default_pool's bucket is chosen at compile time.
inline constexpr std::size_t slab_record_bytes = 48 + alloc::page_bytes / buffer_pool::alignment;
// A slab's record from alloc::default_pool, or null; and its return (null: nothing). Out of
// line: one copy for every paged pool in a program.
[[gnu::noinline]] inline void* take_slab_record() noexcept {
  return alloc::default_pool::allocate<slab_record_bytes, alloc::alignment>();
}
[[gnu::noinline]] inline void give_slab_record(void* record) noexcept {
  alloc::default_pool::deallocate<slab_record_bytes, alloc::alignment>(record);
}
} // namespace detail

// The growing buffer pool (this header's comment).
template <alloc::allocator A = alloc::pages>
class paged_buffer_pool : public buffer_pool {
public:
  // The fewest buffers a shared slab holds: its run is the smallest power-of-two number of
  // pages that holds this many.
  static constexpr std::size_t slab_buffers = 4;
  // The largest stride that shares a slab; above it a buffer is a slab of its own.
  static constexpr std::size_t large_stride = 8192;
  // Buffers in a slab of `buffer_size`-byte buffers (this header's comment).
  [[nodiscard]] static constexpr std::uint32_t slab_count(std::uint32_t buffer_size) noexcept {
    const std::size_t stride = round(buffer_size);
    if (stride > large_stride)
      return 1;
    const std::size_t least = stride * slab_buffers;
    return static_cast<std::uint32_t>(
        std::bit_ceil(least > alloc::page_bytes ? least : alloc::page_bytes) / stride);
  }

  // An empty pool of `buffer_size`-byte buffers (above 0) over `source`, which must
  // outlive it. Takes nothing until the first try_acquire. Constant: a pool with static
  // storage needs no initializer code.
  constexpr explicit paged_buffer_pool(std::uint32_t buffer_size, A source = A{}) noexcept;
  ~paged_buffer_pool();

  // Buffers in one slab (1 for a buffer above large_stride).
  [[nodiscard]] std::uint32_t buffers_per_slab() const noexcept { return per_slab_; }
  [[nodiscard]] const slab_stats& slabs() const noexcept { return slabs_; }
  // The allocator the pool takes from, for a test that switches a stateful one (to refuse).
  [[nodiscard]] A& source() noexcept { return source_; }
  // Whether `address` is in one of the pool's buffers, leased or free: a walk of every
  // slab, for tests and assertions.
  [[nodiscard]] bool owns(const std::byte* address) const noexcept;

private:
  // A slab's header, a record from default_pool (this header's comment); its state bytes
  // follow it in the record.
  struct slab {
    paged_buffer_pool* pool;
    std::byte* first;     // the first buffer
    slab** pprev;         // on partial_ or full_: the link that points here; neither while current
    slab* next;           // the same
    node* free;           // its free buffers, while not current (the base list while it is)
    std::uint32_t count;  // its buffers
    std::uint32_t unused; // its free buffers, while not current
    [[nodiscard]] std::uint8_t* state() noexcept {
      return reinterpret_cast<std::uint8_t*>(this + 1);
    }
  };

  // A slab's run from A: its buffers, nothing else.
  [[nodiscard]] std::size_t run_bytes() const noexcept { return std::size_t{stride_} * per_slab_; }
  static bool grow(buffer_pool& base) noexcept;
  static void release(void* ctx, std::byte* storage) noexcept;
  static void put(slab* home, std::byte* storage, std::uint8_t* state) noexcept;
  // Not inlined: release() calls it in two places, and images link it once.
  [[gnu::noinline]] void join(slab* home, std::byte* storage, std::uint8_t* state) noexcept;
  [[nodiscard]] std::size_t slab_worth() const noexcept { return std::size_t{size_} * per_slab_; }
  slab* take_slab() noexcept;
  // Out of line: release and the destructor both call it. Unlinks a slab on a list.
  [[gnu::noinline]] void give_slab(slab* s) noexcept;
  static void link(slab*& head, slab* item) noexcept;
  static void unlink(slab* item) noexcept;

  [[no_unique_address]] A source_;
  slab* current_ = nullptr; // the slab whose free buffers are the base's list
  slab* partial_ = nullptr; // slabs with a free buffer, the spare among them
  slab* full_ = nullptr;    // slabs with every buffer leased
  slab* spare_ = nullptr;   // a wholly free slab kept, not current; or null
  std::uint32_t per_slab_;  // buffers in one slab: slab_count(buffer_size)
  bool guest_ = false;      // the base list, unless empty, is one guest (this header's comment)
  slab_stats slabs_{};      // updated as slabs are taken and given back
};

} // namespace vtr

#include <vtr/pools/detail/paged_buffer_pool_impl.hpp>
