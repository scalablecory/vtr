// allocators-hosted: the Linux memory provider (mmap), the hosted counterpart of the
// bare-metal span provider; regions go back to the OS on deallocate.
#include <cstdio>
#include <vtr/allocators_hosted/mmap_provider.hpp>

int main() {
  vtr::alloc::mmap_provider p;
  auto r = p.allocate(1 << 20, 4096);
  if (!r)
    return 1;
  (*r)[0] = std::byte{1}; // the memory is usable
  std::printf("mapped %zu bytes (page %zu); provider holds %zu\n", r->size(), p.page_size(),
              p.mapped_bytes());
  p.deallocate(*r, 4096);
  std::printf("after deallocate: %zu\n", p.mapped_bytes());
  return p.mapped_bytes() == 0 ? 0 : 1;
}
