// Verifies the page permissions: each build makes one forbidden access, which must end in
// a diagnosed #PF and a failure exit. VTR_FAULT selects it: 1 reads through a null
// pointer, 2 writes to the image's text, 3 executes a byte of .data.
#include <cstdint>
#include <vtr/platform/platform.hpp>

namespace {
[[maybe_unused]] volatile std::uintptr_t zero = 0; // the compiler cannot see the null pointer
[[maybe_unused]] volatile unsigned char data_code[16] = {0xc3}; // `ret`, in .data (no-execute)
} // namespace

int vtr::platform::app_main() noexcept {
#if VTR_FAULT == 1
  platform::print("about to read through a null pointer\n");
  return *reinterpret_cast<volatile int*>(zero + 8);
#elif VTR_FAULT == 2
  platform::print("about to write to text\n");
  *reinterpret_cast<volatile unsigned char*>(reinterpret_cast<std::uintptr_t>(&app_main)) = 0xc3;
  return 0;
#elif VTR_FAULT == 3
  platform::print("about to execute .data\n");
  reinterpret_cast<void (*)()>(reinterpret_cast<std::uintptr_t>(data_code))();
  return 0;
#else
#error "VTR_FAULT must be 1, 2 or 3"
#endif
}
