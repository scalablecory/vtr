// The request arenas' memory on every web host (decision 0114): a buffer pool of pages,
// `arena_pages`, over heap memory taken when the host starts, and the alloc::arena_memory
// every connection's requests draw from (http's and http2's servers, through https.hpp's
// server too). A request's arena takes a page from the pool as it needs one; a page past
// the pool's count, or a block larger than a page, is a heap run (alloc::arena), so the
// count bounds what the pool keeps, not what a request may use: the server's limits bound
// that. The page size is a host option (Linux: `--arena-page N`; the twin: its
// environment's `arena_page_bytes`), default_arena_page_bytes by default.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web_host/limits.hpp>

namespace vtr::web_host {

// A page's bytes when the host is given no other: a request's head, fields and a plain
// handler's work fit one (hello_web_memory measures the pages each route takes).
inline constexpr std::uint32_t default_arena_page_bytes = 4096;
// The pages the pool holds: two per connection served at once.
inline constexpr std::uint32_t arena_page_count = 2 * max_connections;

// The pool of arena pages and the arena memory over it; neither moves (the memory points
// at the pool, and every request's arena at the memory), so a host keeps one for the
// server's life.
class arena_pages {
public:
  // A pool of `count` pages of `page_bytes` each (more than 0), its memory from the heap.
  explicit arena_pages(std::uint32_t page_bytes = default_arena_page_bytes,
                       std::uint32_t count = arena_page_count)
      : bytes_(new std::byte[buffer_pool::memory_required(page_bytes, count)]),
        pool_(std::span<std::byte>(bytes_, buffer_pool::memory_required(page_bytes, count)),
              page_bytes, count),
        memory_{.pages = &pool_, .page_bytes = page_bytes} {
    VTR_ASSERT(page_bytes > 0);
  }
  arena_pages(const arena_pages&) = delete;
  arena_pages& operator=(const arena_pages&) = delete;
  // Every arena over memory() must be gone first.
  ~arena_pages() { delete[] bytes_; }

  // What the server's connections take their requests' arenas over.
  [[nodiscard]] alloc::arena_memory& memory() noexcept { return memory_; }
  // The pages: their size, count and use (stats()).
  [[nodiscard]] const buffer_pool& pool() const noexcept { return pool_; }

private:
  std::byte* bytes_;           // the pool's memory, from the heap; freed with this
  buffer_pool pool_;           // the pages, over bytes_
  alloc::arena_memory memory_; // pages from pool_, runs from the heap
};

} // namespace vtr::web_host
