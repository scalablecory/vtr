// Exercise the selected platform's actual C ABI provider through a volatile pointer.
#include <cstddef>
#include <vtr/platform/platform.hpp>

extern "C" void* probe_memchr(const void*, int, std::size_t) noexcept __asm__("memchr");

int vtr::platform::app_main() noexcept {
  auto* volatile search = &probe_memchr;
  const unsigned char bytes[]{0x80, 0x23, 0xff, 0x23, 0};
  if (search(bytes, 0x23, 5) != bytes + 1 || search(bytes + 2, 0x23, 3) != bytes + 3)
    return 1;
  if (search(bytes, -1, 5) != bytes + 2 || search(bytes, 0x180, 5) != bytes)
    return 2;
  if (search(bytes, 0, 4) != nullptr || search(bytes, 0, 5) != bytes + 4)
    return 3;
  if (search(bytes, 0x42, 5) != nullptr || search(bytes, 0x80, 0) != nullptr)
    return 4;
  platform::print("memchr contract ok\n");
  return 0;
}
