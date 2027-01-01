// A default pool that can be emptied, for a test of what a refused coroutine frame does: the
// program's system page source is a few chunks of its own, and `emptied_pool` holds everything
// the pool still has. One source file of the program includes this header, which defines
// take_system_chunks and give_system_chunks (pages.hpp). The program leaves the build's page
// source out, and has the default pool use this one under the sanitizers as well:
//
//   set_target_properties(TEST PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
//   target_compile_definitions(TEST PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
//
// To refuse exactly the n-th frame of an operation, each in turn, use refuse_nth.hpp: an
// emptied pool reaches only the first frame that is taken after it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>

namespace vtr::refused_frames {
inline constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;
// Room for the page that each of the pool's block sizes may keep once it was emptied.
inline constexpr std::size_t chunks = 8;
inline std::byte room[(chunks + 1) * chunk]; // holds them aligned to their size
inline std::array<bool, chunks> taken{};
inline std::byte* first_chunk() noexcept {
  return room + (chunk - reinterpret_cast<std::uintptr_t>(room) % chunk) % chunk;
}
} // namespace vtr::refused_frames

namespace vtr::alloc {
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  using namespace refused_frames;
  if (bytes != chunk || align > chunk)
    return nullptr;
  for (std::size_t i = 0; i < chunks; ++i)
    if (!std::exchange(taken[i], true))
      return first_chunk() + i * chunk;
  return nullptr;
}
void give_system_chunks(void* block, std::size_t) noexcept {
  using namespace refused_frames;
  taken[static_cast<std::size_t>(static_cast<std::byte*>(block) - first_chunk()) / chunk] = false;
}
void cool_system_pages(void*, std::size_t) noexcept {}
} // namespace vtr::alloc

namespace vtr::refused_frames {

// Everything the default pool still has, for as long as this lives. A block freed meanwhile is
// the pool's again.
struct emptied_pool {
  emptied_pool() {
    for (std::size_t n = chunk; n > 16384; n /= 2)
      take(n);
    for (std::size_t n = 16384; n != 0; n -= 16) // every size a frame may have
      take(n);
  }
  emptied_pool(const emptied_pool&) = delete;
  emptied_pool& operator=(const emptied_pool&) = delete;
  ~emptied_pool() {
    for (const auto& [p, n] : blocks_)
      vtr::alloc::default_pool::deallocate(p, n);
  }

private:
  void take(std::size_t n) {
    while (void* p = vtr::alloc::default_pool::allocate(n))
      blocks_.emplace_back(p, n);
  }
  std::vector<std::pair<void*, std::size_t>> blocks_;
};

// The frames the default pool has given so far.
inline std::uint64_t frames_given() noexcept {
  const auto s = vtr::alloc::default_pool::stats();
  return s.allocations + s.large;
}

} // namespace vtr::refused_frames
