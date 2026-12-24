// A megabyte from Windows, aligned for a device or for huge tables, and given back.
#include <cstdio>
#include <vtr/allocators_windows/virtual_provider.hpp>

int main() {
  vtr::alloc::virtual_provider windows;
  const auto got = windows.allocate(1 << 20, 1 << 21); // 1 MiB, at a multiple of 2 MiB
  if (!got) {
    std::puts("Windows has no more memory to promise");
    return 1;
  }
  (*got)[0] = std::byte{1};
  std::printf("%zu bytes of ours, in pages of %zu\n", windows.mapped_bytes(), windows.page_size());
  windows.deallocate(*got, 1 << 21);
  std::printf("%zu bytes of ours\n", windows.mapped_bytes());
}
