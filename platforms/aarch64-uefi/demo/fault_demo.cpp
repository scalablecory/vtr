// Verifies the exception handling: each build makes one forbidden access or executes one
// bad instruction, which must end in a diagnosis, a panic and a failure exit. VTR_FAULT
// selects it: 1 reads through a null pointer, 2 writes to the image's text, 3 executes
// .data, 4 overflows the main stack into its guard page, 5 executes an undefined
// instruction, 6 faults on SP_EL1 with the exception stack exhausted.
#include <cstdint>
#include <vtr/platform/platform.hpp>

namespace {
[[maybe_unused]] volatile std::uintptr_t zero = 0; // the compiler cannot see the null pointer
// `ret` (0xd65f03c0), in .data (no-execute).
[[maybe_unused]] volatile std::uint32_t data_code[4] = {0xd65f03c0u};

// Each frame holds 512 bytes the compiler must keep (volatile), and the addition after
// the call keeps it from becoming a loop.
[[maybe_unused]] int recurse(int depth) noexcept {
  volatile char pad[512];
  pad[0] = static_cast<char>(depth);
  if (depth > 1'000'000)
    return pad[0];
  return recurse(depth + 1) + pad[0];
}
} // namespace

int vtr::platform::app_main() noexcept {
#if VTR_FAULT == 1
  platform::print("about to read through a null pointer\n");
  return *reinterpret_cast<volatile int*>(zero + 8);
#elif VTR_FAULT == 2
  platform::print("about to write to text\n");
  *reinterpret_cast<volatile std::uint32_t*>(reinterpret_cast<std::uintptr_t>(&app_main)) = 0;
  return 0;
#elif VTR_FAULT == 3
  platform::print("about to execute .data\n");
  reinterpret_cast<void (*)()>(reinterpret_cast<std::uintptr_t>(data_code))();
  return 0;
#elif VTR_FAULT == 4
  platform::print("about to overflow the main stack\n");
  return recurse(0);
#elif VTR_FAULT == 5
  platform::print("about to execute an undefined instruction\n");
  asm volatile(".inst 0x00000000"); // UDF #0
  return 0;
#elif VTR_FAULT == 6
  // An exception handler that exhausted its stack (M3 review M3A-8): on SP_EL1 at the
  // top of page 0 (unmapped), so the entry frame itself faults. Without the vectors'
  // restart at the exception stack's top this faults again forever: a hang, not a report.
  platform::print("about to fault on an exhausted exception stack\n");
  asm volatile("msr spsel, #1\n"
               "mov x9, #4096\n"
               "mov sp, x9\n"
               ".inst 0x00000000" ::
                   : "x9", "memory");
  return 0;
#else
#error "VTR_FAULT must be 1 to 6"
#endif
}
