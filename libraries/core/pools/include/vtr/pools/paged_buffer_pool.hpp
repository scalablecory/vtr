// A buffer pool that grows by slabs taken from an allocator of the family and gives empty
// ones back (decision 0113 item 7): a buffer_pool (buffer_pool.hpp) with no memory of its
// own until the first try_acquire, so code that takes `buffer_pool&` takes it unchanged.
//
// paged_buffer_pool<A = alloc::pages>:
//   - Slabs: a buffer whose stride (its size rounded to buffer_pool::alignment) is at most
//     large_stride shares a slab_bytes run from A with others; the run's start holds the
//     slab's header (its pool, its first buffer, its list links, its free buffers and their
//     count, then one state byte per buffer), the buffers follow. A larger buffer is a slab
//     of its own: a run of exactly its stride from A (the page heap rounds it to a power of
//     two of pages: a 128 KiB buffer costs 128 KiB), with its header in a record kept in a
//     record page (record_page_bytes from A, aligned to its size, holding many records).
//   - Leases: each lease's context is its buffer's slab header, so a release checks the
//     pointer against that slab's buffers and the buffer's state byte: a pointer that is not
//     one of the slab's buffers, and a release of a buffer not leased, panic.
//   - Growth: the base pool's free list is the current slab's. When it is empty, the
//     current slab (all leased) goes to the full list and a slab with free buffers becomes
//     current, else a new one is taken from A. A refusal is an empty lease, counted in
//     pool_stats::acquire_failures and slab_stats::refusals (decision 0113 item 1: running
//     out is a value).
//   - Give-back, with one spare (decision 0113, C3): a release into a slab that is not
//     current pushes on that slab's own list; one that empties it gives it back to A when
//     the pool's other free buffers fill a slab, else keeps it as the spare. A release into
//     the current slab gives the spare back once the other free buffers fill a slab. So an
//     idle pool holds at most its current slab and one spare. A record page goes back to A
//     when its last record does.
// A must outlive the pool (a stateful one is passed as alloc::allocator_ref). Single core,
// as buffer_pool. Every lease must be released before the pool is destroyed (asserted); the
// destructor gives every slab back.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr {

// What a paged_buffer_pool took from its allocator and gave back.
struct slab_stats {
  std::size_t slabs = 0;      // slabs held now
  std::size_t taken = 0;      // slabs taken from the allocator since construction
  std::size_t given_back = 0; // slabs given back to it
  std::size_t refusals = 0;   // slab or record-page requests the allocator refused
};

// The growing buffer pool (this header's comment).
template <alloc::allocator A = alloc::pages>
class paged_buffer_pool : public buffer_pool {
public:
  // The run a slab of small buffers takes from A.
  static constexpr std::size_t slab_bytes = std::size_t{64} * 1024;
  // The largest stride that shares a slab; above it a buffer is a slab of its own.
  static constexpr std::size_t large_stride = slab_bytes / 8;
  // The run a page of large buffers' records takes from A (aligned to its size).
  static constexpr std::size_t record_page_bytes = 4096;

  // An empty pool of `buffer_size`-byte buffers (above 0) over `source`, which must
  // outlive it. Takes nothing until the first try_acquire.
  explicit paged_buffer_pool(std::uint32_t buffer_size, A source = A{}) noexcept;
  ~paged_buffer_pool();

  // Buffers in one slab (1 for a buffer above large_stride).
  [[nodiscard]] std::uint32_t buffers_per_slab() const noexcept { return per_slab_; }
  [[nodiscard]] const slab_stats& slabs() const noexcept { return slabs_; }
  // Whether `address` is in one of the pool's buffers, leased or free: a walk of every
  // slab, for tests and assertions.
  [[nodiscard]] bool owns(const std::byte* address) const noexcept;

private:
  // A slab's header (this header's comment); its state bytes follow it.
  struct slab {
    paged_buffer_pool* pool;
    std::byte* first;     // the first buffer
    slab* prev;           // on partial_ or full_; neither while current
    slab* next;           // the same; a free record's next free record
    node* free;           // its free buffers, while not current (the base list while it is)
    std::uint32_t count;  // its buffers
    std::uint32_t unused; // its free buffers, while not current
    [[nodiscard]] std::uint8_t* state() noexcept {
      return reinterpret_cast<std::uint8_t*>(this + 1);
    }
  };
  // A record page's header; the records (a slab and one state byte each) follow it.
  struct record_page {
    record_page* prev; // on open_records_ while it has a free record
    record_page* next;
    slab* free;         // its free records, linked through slab::next
    std::uint32_t used; // records handed out
  };
  static constexpr std::size_t record_bytes =
      (sizeof(slab) + 1 + alignof(slab) - 1) / alignof(slab) * alignof(slab);
  static constexpr std::size_t records_offset =
      (sizeof(record_page) + alignof(slab) - 1) / alignof(slab) * alignof(slab);
  static constexpr std::size_t records_per_page =
      (record_page_bytes - records_offset) / record_bytes;

  [[nodiscard]] bool large() const noexcept { return stride_ > large_stride; }
  [[nodiscard]] static std::uint32_t small_count(std::size_t stride) noexcept;
  static bool grow(buffer_pool& base) noexcept;
  static void release(void* ctx, std::byte* storage) noexcept;
  static void put(slab* home, std::byte* storage, std::uint8_t* state) noexcept;
  slab* take_slab() noexcept;
  void give_slab(slab* s) noexcept;
  slab* take_record() noexcept;
  void give_record(slab* r) noexcept;
  template <class T>
  static void link(T*& head, T* item) noexcept;
  template <class T>
  static void unlink(T*& head, T* item) noexcept;

  [[no_unique_address]] A source_;
  slab* current_ = nullptr;             // the slab whose free buffers are the base's list
  slab* partial_ = nullptr;             // slabs with a free buffer, the spare among them
  slab* full_ = nullptr;                // slabs with every buffer leased
  slab* spare_ = nullptr;               // a wholly free slab kept, not current; or null
  record_page* open_records_ = nullptr; // record pages with a free record
  std::uint32_t per_slab_;              // buffers in one slab
  slab_stats slabs_{};                  // updated as slabs are taken and given back
};

} // namespace vtr

#include <vtr/pools/detail/paged_buffer_pool_impl.hpp>
