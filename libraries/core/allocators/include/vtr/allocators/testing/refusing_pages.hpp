// A system page source that a test can close, for a test of what a program does when the
// machine has no memory left: `alloc::testing::no_more_pages = true`, and the page heap gets
// no other chunk. It is over the C++ library's operator new, so it needs no system's calls.
// One source file of the program includes this header, which defines take_system_chunks and
// give_system_chunks (pages.hpp). The program leaves the build's page source out, and has the
// page heap use this one under the sanitizers as well:
//
//   set_target_properties(TEST PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
//   target_compile_definitions(TEST PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
//
// refused_frames.hpp has a source of a few chunks, for a pool that is emptied whole.
#pragma once

#include <cstddef>
#include <new>
#include <vtr/allocators/pages.hpp>

namespace vtr::alloc {

namespace testing {
inline bool no_more_pages = false;
inline constexpr std::align_val_t chunk_alignment{VTR_ALLOC_PAGE_CHUNK_BYTES};
} // namespace testing

void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  if (testing::no_more_pages || align > static_cast<std::size_t>(testing::chunk_alignment))
    return nullptr;
  return ::operator new(bytes, testing::chunk_alignment, std::nothrow);
}
void give_system_chunks(void* chunks, std::size_t) noexcept {
  ::operator delete(chunks, testing::chunk_alignment);
}
void cool_system_pages(void*, std::size_t) noexcept {}

} // namespace vtr::alloc
