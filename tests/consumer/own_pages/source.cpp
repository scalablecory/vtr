// A page source of the program's own: the C library's memory. It says that it is asked.
#include <cstddef>
#include <cstdio>
#include <cstdlib>

// Declared in <vtr/allocators/pages.hpp>. A chunk given back must stay readable.
namespace vtr::alloc {
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  std::puts("from its own source");
  return std::aligned_alloc(align, bytes);
}
void give_system_chunks(void*, std::size_t) noexcept {}
void cool_system_pages(void*, std::size_t) noexcept {}
} // namespace vtr::alloc
