// The request arenas' memory on every web host (decision 0114): the alloc::arena_memory
// every connection's requests draw from (http's and http2's servers, through https.hpp's
// server too). A request's arena takes a page of the host's page size from the heap as it
// needs one (the heap takes chunks from the page source on demand: on UEFI the chunked page
// heap, decision 0113), and a block larger than a page is a heap run of its own. A page
// given back is kept as the one spare for the next request, the rest go back to the heap
// at once, so the memory holds no page for an idle connection and no more than one between
// requests; nothing is reserved when the host starts. The server's limits bound what a
// request may use. A take that finds no memory ends the program (decision 0295). The page
// size is a host option (Linux: `--arena-page N`; the twin: its environment's
// `arena_page_bytes`; UEFI: default_arena_page_bytes).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::web_host {

// A page's bytes when the host is given no other: a request's head, fields and a plain
// handler's work fit one (hello_web_memory measures the pages each route takes).
inline constexpr std::uint32_t default_arena_page_bytes = 4096;

// The arena memory of one host: heap pages of one size and the one spare. Neither copied
// nor moved (every request's arena points at the memory), so a host keeps one for the
// server's life; the spare goes back to the heap when it is destroyed.
class arena_pages {
public:
  // Pages of `page_bytes` (more than 0) from the heap.
  explicit arena_pages(std::uint32_t page_bytes = default_arena_page_bytes) noexcept
      : memory_{.page_bytes = page_bytes} {
    VTR_ASSERT(page_bytes > 0);
  }
  arena_pages(const arena_pages&) = delete;
  arena_pages& operator=(const arena_pages&) = delete;
  // Every arena over memory() must be gone first.
  ~arena_pages() = default;

  // What the server's connections take their requests' arenas over; its stats count the
  // pages taken and given, and its `spare` the page kept.
  [[nodiscard]] alloc::arena_memory& memory() noexcept { return memory_; }
  [[nodiscard]] const alloc::arena_memory& memory() const noexcept { return memory_; }

private:
  alloc::arena_memory memory_; // heap pages of the host's size, one spare kept
};

} // namespace vtr::web_host
