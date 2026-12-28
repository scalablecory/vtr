// Reset, the vector table, the boot ROM's IMAGE_DEF block and the report of a fault, for a
// Raspberry Pi Pico 2 (Cortex-M33 in Secure state). The boot ROM looks for the block in the
// first 4 KiB of flash, sees no ENTRY_POINT or VECTOR_TABLE item in it, and enters through the
// vector table at the image's start: the stack pointer at +0, reset at +4 (RP2350 datasheet
// 5.9.5). Written from the datasheet; it has not run on a board.
// The table, the block and the copying in vtr_pico2_first() are mirrored in
// platforms/rp2350-gpsdo-hat/src/startup.cpp: change both.
#include <cstdint>
#include <vtr/pico2/rest.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/platform/platform.hpp>

extern "C" {
// From link.ld.
extern std::uint32_t __data_load[], __data_start[], __data_end[], __bss_start[], __bss_end[];
extern std::uint32_t __stack_bottom[], __stack_top[];
extern void (*__init_array_start[])();
extern void (*__init_array_end[])();
[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept;
void vtr_pico2_fault() noexcept;
[[noreturn]] void vtr_pico2_reset() noexcept; // the ELF's entry too (link.ld)
[[noreturn]] void vtr_pico2_first() noexcept; // what it goes on with
// board.cpp: what ends an earlier program, and what the pins do when this one ends.
void vtr_pico2_begin() noexcept;
void vtr_pico2_rest() noexcept;
}

namespace vtr::platform::detail {
// runtime.cpp: the system pages, before any allocation; and a panic's text without printf.
void setup_pages() noexcept;
void say(const char* text) noexcept;
void say_hex(std::uint32_t value) noexcept;
} // namespace vtr::platform::detail

namespace {

constexpr unsigned external_irqs = 52; // the RP2350's NVIC lines (datasheet 3.2)
// The processor's own registers (datasheet 3.7.5).
constexpr std::uintptr_t scb_vtor = 0xe000ed08, scb_cfsr = 0xe000ed28, scb_hfsr = 0xe000ed2c,
                         scb_icsr = 0xe000ed04, scb_scr = 0xe000ed10, mpu_ctrl = 0xe000ed94,
                         systick_ctrl = 0xe000e010, nvic_disable = 0xe000e180,
                         nvic_clear_pending = 0xe000e280,
                         nmi_mask = 0xe0080000; // which lines are an NMI (Tables 368 and 369)

[[nodiscard]] std::uint32_t load(std::uintptr_t at) noexcept {
  return *reinterpret_cast<const volatile std::uint32_t*>(at);
}
void store(std::uintptr_t at, std::uint32_t value) noexcept {
  *reinterpret_cast<volatile std::uint32_t*>(at) = value;
}

// Whether the variables have their first values. Before that they hold anything, so no variable
// can say it: a register of the processor does that has no other use while interrupts are masked.
[[nodiscard]] bool variables_are_set() noexcept {
  std::uint32_t basepri;
  asm volatile("mrs %0, basepri" : "=r"(basepri));
  return basepri == 0;
}

// A pico2::computer polls and has no handler, so interrupts stay masked in the whole program.
void unmasked() noexcept {
  vtr_panic_handler("an interrupt was taken: a program for the Pico 2 keeps them masked", "", 0);
}

using handler = void (*)() noexcept;
struct vector_table {
  std::uint32_t* stack;
  handler core[15];
  handler external[external_irqs];
};
constexpr vector_table make_table() noexcept {
  vector_table t{};
  t.stack = __stack_top;
  t.core[0] = &vtr_pico2_reset;
  // 2 to 7 are the NMI and the faults. While interrupts are masked every fault arrives as 3, the
  // HardFault, which nothing masks.
  for (unsigned e = 2; e <= 15; ++e)
    t.core[e - 1] = e <= 7 ? &vtr_pico2_fault : &unmasked;
  for (auto& h : t.external)
    h = &unmasked;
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

// `frame`: what the processor stacked: r0 to r3, r12, lr, pc, xPSR.
extern "C" [[noreturn, gnu::used]] void
vtr_pico2_fault_report(const std::uint32_t* frame) noexcept {
  if (!variables_are_set()) { // what the report reads has its first value now
    vtr::pico2::detail::resting = nullptr;
    vtr::pico2::detail::blinks = 0;
    vtr::pico2::console = nullptr;
  }
  vtr_pico2_rest(); // before the text, which takes milliseconds
  using vtr::platform::detail::say;
  using vtr::platform::detail::say_hex;
  const std::uint32_t cfsr = load(scb_cfsr);
  std::uint32_t number;
  asm volatile("mrs %0, ipsr" : "=r"(number));
  say("\nvtr exception ");
  say_hex(number & 0x1ff);
  say(": cfsr ");
  say_hex(cfsr);
  say(" hfsr ");
  say_hex(load(scb_hfsr));
  // UFSR.STKOF: the stack was full, and nothing was stacked.
  if ((cfsr & (1u << 20)) != 0)
    vtr_panic_handler("the stack is full", "", 0);
  say(" pc ");
  say_hex(frame[6]);
  say(" lr ");
  say_hex(frame[5]);
  vtr_panic_handler("cpu exception", "", 0);
}

// The report goes on below the stack that the program had. After an overflow that is below the
// stack's end, in memory that the program allocates from and will not use again: so the limit is
// lifted, and no memory is kept back for a second stack.
extern "C" [[gnu::naked]] void vtr_pico2_fault() noexcept {
  asm volatile("mrs r0, msp\n\t"
               "movs r1, #0\n\t"
               "msr msplim, r1\n\t"
               "b vtr_pico2_fault_report");
}

// A debugger may jump here without a reset, from a program that stopped anywhere. So this is no
// C++: the stack is first the main one, then at its top, and only then has it its limit, below
// which an overflow faults. BASEPRI is not zero from here until the variables have their first
// values (variables_are_set).
extern "C" [[gnu::naked, noreturn]] void vtr_pico2_reset() noexcept {
  asm volatile("cpsid i\n\t"
               "movs r0, #0\n\t"
               "msr msplim, r0\n\t"
               "msr control, r0\n\t"
               "isb\n\t"
               "ldr r0, =__stack_top\n\t"
               "msr msp, r0\n\t"
               "ldr r0, =__stack_bottom\n\t"
               "msr msplim, r0\n\t"
               "movs r0, #0x80\n\t"
               "msr basepri, r0\n\t"
               "b vtr_pico2_first\n\t"
               ".ltorg");
}

// What a reset of the processor clears, for a start without one: it would end every sleep at
// once, or have a later fault told as another one.
static void clear_processor() noexcept {
  store(nmi_mask, 0); // first: PRIMASK masks no NMI
  store(nmi_mask + 4, 0);
  store(systick_ctrl, 0);
  store(scb_icsr, 1u << 27 | 1u << 25); // PendSV and SysTick pend no more
  store(scb_scr, 0);                    // WFI is the light sleep, and returns
  store(mpu_ctrl, 0);
  for (std::uintptr_t word = 0; word < 8; word += 4) {
    store(nvic_disable + word, ~std::uint32_t{0});
    store(nvic_clear_pending + word, ~std::uint32_t{0});
  }
  store(scb_cfsr, ~std::uint32_t{0}); // write one to clear, as the next
  store(scb_hfsr, ~std::uint32_t{0});
}

extern "C" [[noreturn, gnu::used]] void vtr_pico2_first() noexcept {
  // The datasheet does not say that the boot ROM leaves the table's address here; its own reset
  // value is 0, the boot ROM's table.
  *reinterpret_cast<volatile std::uint32_t*>(scb_vtor) =
      reinterpret_cast<std::uintptr_t>(&vtr_vectors);
  clear_processor();
  // Before the variables have their first values: a DMA channel of an earlier program may still
  // write to them.
  vtr_pico2_begin();
  // The compiler may turn these loops into memcpy and memset calls; both are code in .text that
  // uses no data.
  for (std::uint32_t *s = __data_load, *d = __data_start; d < __data_end;)
    *d++ = *s++;
  for (std::uint32_t* d = __bss_start; d < __bss_end;)
    *d++ = 0;
  asm volatile("msr basepri, %0" ::"r"(0) : "memory");
  vtr::platform::detail::setup_pages();
  for (auto* f = __init_array_start; f < __init_array_end; ++f)
    (*f)();
  vtr::platform::finish(vtr::platform::app_main());
}
