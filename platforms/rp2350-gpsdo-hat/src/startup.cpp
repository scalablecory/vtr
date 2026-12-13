// Reset, the vector table and the boot ROM's IMAGE_DEF block of the GPSDO HAT's RP2350
// image (Cortex-M33 in Secure state). The boot ROM verifies the block (within the first
// 4 KiB of flash), sees no ENTRY_POINT or VECTOR_TABLE item, and enters through the
// vector table at the image's start: the main stack pointer at +0, reset at +4 (RP2350
// datasheet 5.9.5; design/hardware/gpsdo-hat-research/f1-rp2350.md, "Boot and flash").
#include <cstdint>

extern "C" {
// From link.ld.
extern std::uint32_t __data_load[], __data_start[], __data_end[], __bss_start[], __bss_end[];
extern std::uint32_t __stack_bottom[], __stack_top[];
extern void (*__init_array_start[])();
extern void (*__init_array_end[])();
[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept;
}

namespace vtr::gpsdo_hat::image {
[[noreturn]] void run() noexcept; // main.cpp
}

namespace {

constexpr unsigned external_irqs = 52; // the RP2350's NVIC lines (datasheet 3.2)

[[noreturn]] void reset() noexcept;
// No interrupt is enabled: the run loop polls. One that comes anyway, or a fault, ends in
// a panic, which the run loop's watchdog (item F5) will turn into a reset.
void fault() noexcept { vtr_panic_handler("cpu exception", "", 0); }
void unexpected() noexcept { vtr_panic_handler("unexpected interrupt", "", 0); }

using handler = void (*)() noexcept;
struct vector_table {
  std::uint32_t* stack;
  handler core[15];
  handler external[external_irqs];
};

constexpr vector_table make_table() noexcept {
  vector_table t{};
  t.stack = __stack_top;
  t.core[0] = &reset;
  for (unsigned e = 2; e <= 15; ++e)
    t.core[e - 1] = e <= 7 ? &fault : &unexpected;
  for (auto& h : t.external)
    h = &unexpected;
  return t;
}

} // namespace

extern "C" [[gnu::section(".vectors"), gnu::used]] constinit const vector_table vtr_vectors =
    make_table();

// The minimum Arm Secure IMAGE_DEF (datasheet 5.9.5.1, Table 503): the start marker, an
// IMAGE_TYPE item (EXE, Secure, Arm, RP2350), the LAST item, a relative link of 0 (a loop
// of this block alone) and the end marker.
extern "C"
    [[gnu::section(".image_def"), gnu::used]] constinit const std::uint32_t vtr_image_def[5] = {
        0xffffded3, 0x10210142, 0x000001ff, 0x00000000, 0xab123579};

namespace {
[[noreturn]] void reset() noexcept {
  asm volatile("cpsid i" ::: "memory");
  // The main stack's limit: an overflow faults instead of corrupting .bss.
  asm volatile("msr msplim, %0" ::"r"(__stack_bottom));
  for (std::uint32_t *s = __data_load, *d = __data_start; d < __data_end;)
    *d++ = *s++;
  for (std::uint32_t* d = __bss_start; d < __bss_end;)
    *d++ = 0;
  for (auto* f = __init_array_start; f < __init_array_end; ++f)
    (*f)();
  vtr::gpsdo_hat::image::run();
}
} // namespace
