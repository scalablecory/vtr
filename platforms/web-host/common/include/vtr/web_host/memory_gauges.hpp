// The memory gauges of /metrics (decision 0116 amendment A3): `pool_registry`, the list of
// the host's buffer pools a host with web::metrics builds once its parts are, and
// `fill_memory`, which reads it, the page heap, the default pool's chunks and the request
// arenas into the document's `memory` object (<vtr/web/metrics.hpp> says what each member
// counts). A pool joins the registry only when the host lists it: the host's set walks its
// own pools and each part's (a part's `list_pools(registry)`) under web::metrics, so a
// program without the option has no registry, no list and no call. Included by
// <vtr/web/metrics.hpp> only; the hosts name the registry through host_view.hpp's
// declaration, in code compiled only with the option.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/json/fields.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::web_host {

// One pool's gauge as /metrics answers it: its name, its buffers' usable size, the buffers
// it holds now (leased or free), how many are leased, the bytes they take (each buffer's
// stride: its size rounded to buffer_pool::alignment), and the acquires it refused. Not each
// of these is a refused request: http asks an empty pool before it lets an answer wait for
// the next one. The registry keeps the pool beside it and refreshes the counts on each read.
struct pool_gauge {
  std::string_view name;
  std::uint64_t buffer_bytes = 0, buffers = 0, leased = 0, bytes = 0, failures = 0;
  const buffer_pool* pool = nullptr; // the pool read; not in the document
  static constexpr auto json =
      vtr::json::fields("name", &pool_gauge::name, "buffer_bytes", &pool_gauge::buffer_bytes,
                        "buffers", &pool_gauge::buffers, "leased", &pool_gauge::leased, "bytes",
                        &pool_gauge::bytes, "failures", &pool_gauge::failures);
};

// The pools a host lists for /metrics (the header comment), in the order listed. Its
// entries take pages from `Pages` as pools join (a page holds 64; it doubles past that):
// the hosts' `pool_registry` takes them from the heap (alloc::pages); a test passes a
// source that refuses (static `allocate(bytes)`, null when refused, and `deallocate(p,
// bytes)`, as alloc::pages has). A join the source refuses leaves that pool out and counts
// it (unlisted()): exhaustion is a value here, never a wait (decision 0124). Single core:
// the host's executor lists and reads. Neither copied nor moved: the host view's hook
// refers to its owner.
template <class Pages>
class basic_pool_registry {
public:
  basic_pool_registry() noexcept = default;
  basic_pool_registry(const basic_pool_registry&) = delete;
  basic_pool_registry& operator=(const basic_pool_registry&) = delete;
  ~basic_pool_registry() { Pages::deallocate(entries_, capacity_ * sizeof(pool_gauge)); }

  // Lists `pool` under `name` (static text); both must outlive the registry. Out of line:
  // a host lists a dozen pools, one call each.
  [[gnu::noinline]] void add(std::string_view name, const buffer_pool& pool) noexcept {
    if (count_ == capacity_ && !grow()) {
      ++unlisted_;
      return;
    }
    entries_[count_++] = pool_gauge{.name = name, .pool = &pool};
  }

  // Each listed pool's gauge, read now. The span is valid until the next add.
  [[nodiscard]] std::span<const pool_gauge> read() const noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
      pool_gauge& gauge = entries_[i];
      const buffer_pool& pool = *gauge.pool;
      const std::uint64_t stride =
          (std::uint64_t{pool.buffer_size()} + buffer_pool::alignment - 1) /
          buffer_pool::alignment * buffer_pool::alignment;
      gauge.buffer_bytes = pool.buffer_size();
      gauge.buffers = pool.count();
      gauge.leased = pool.count() - pool.available();
      gauge.bytes = stride * pool.count();
      gauge.failures = pool.stats().acquire_failures;
    }
    return {entries_, count_};
  }
  // Pools left out because the page source refused the registry's room for them.
  [[nodiscard]] std::uint64_t unlisted() const noexcept { return unlisted_; }

  // `memory` of /metrics (Metrics: web::server_metrics): the page heap's gauge where the
  // build has one (not under the sanitizers' ::operator new), the default pool's chunks on
  // the calling core (the executor's: every coroutine frame), each pool listed, and the
  // request arenas' memory (`arenas`, web_host::arena_pages'). A member, so a host's set
  // names it only through its registry, in code compiled with web::metrics alone.
  template <class Metrics>
  void fill_memory(Metrics& out, const alloc::arena_memory& arenas) const noexcept;

private:
  // Doubles the entries' room (a page first); false, nothing changed, when the source
  // refuses.
  [[gnu::noinline]] bool grow() noexcept {
    const std::size_t more =
        capacity_ == 0 ? alloc::page_bytes / sizeof(pool_gauge) : capacity_ * 2;
    auto* room = static_cast<pool_gauge*>(Pages::allocate(more * sizeof(pool_gauge)));
    if (room == nullptr)
      return false;
    if (count_ != 0)
      std::memcpy(static_cast<void*>(room), entries_, count_ * sizeof(pool_gauge));
    Pages::deallocate(entries_, capacity_ * sizeof(pool_gauge));
    entries_ = room;
    capacity_ = more;
    return true;
  }

  // The entries, from `Pages` (null before the first add); read() rewrites their counts,
  // which is why a const read writes through the pointer.
  pool_gauge* entries_ = nullptr;
  std::size_t count_ = 0, capacity_ = 0; // entries listed, and room for; changed by add
  std::uint64_t unlisted_ = 0;           // adds the source refused
};

// The hosts' registry, its entries from the heap; also declared in <vtr/web/host_view.hpp>.
using pool_registry = basic_pool_registry<alloc::pages>;

template <class Pages>
template <class Metrics>
void basic_pool_registry<Pages>::fill_memory(Metrics& out,
                                             const alloc::arena_memory& arenas) const noexcept {
  auto& memory = out.memory.emplace();
#if !VTR_ALLOC_PAGES_FROM_NEW && VTR_ALLOC_PAGE_CHUNK_BYTES > 0
  const alloc::page_gauge pages = alloc::system_pages_gauge();
  memory.page_heap.emplace();
  memory.page_heap->page_bytes = alloc::page_bytes;
  memory.page_heap->taken = pages.taken;
  memory.page_heap->held = pages.held;
  memory.page_heap->free = pages.free;
#endif
  const alloc::default_pool::chunk_counts chunks = alloc::default_pool::chunks();
  memory.default_pool = {.chunks = chunks.held, .given_back = chunks.given_back};
  memory.pools = read();
  memory.pools_unlisted = unlisted_;
  const alloc::arena_stats& used = arenas.stats;
  memory.arenas = {.page_bytes = arenas.page_bytes,
                   .pages = used.pages_taken - used.pages_given,
                   .runs = used.runs_taken - used.runs_given,
                   .spare = arenas.spare.page != nullptr,
                   .refusals = used.refusals,
                   .peak_used = used.peak_used,
                   .peak_held = used.peak_held};
}

} // namespace vtr::web_host
