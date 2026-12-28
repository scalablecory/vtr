// The Pico 2's start-up, runtime and linker script on a Cortex-M33 that QEMU has: the board
// mps2-an505, which finds its vector table at the same address. Its memory is elsewhere: a linker
// symbol moves it. VTR_CASE_... chooses how the program ends (CMakeLists.txt has what each must
// print).
#include <cstddef>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/platform/platform.hpp>
#if defined(VTR_CASE_traced_task)
#define VTR_CASE_traced
#include <vtr/coro/detached.hpp>
#endif
#if defined(VTR_CASE_traced)
#include <vtr/throw_trace/print.hpp>
#endif

#include "an505.hpp"

extern "C" const vtr::rp2350::pin_levels __pico2_lists_start[], __pico2_lists_end[]; // link.ld

namespace {

namespace pico = vtr::pico2;
using vtr::platform::print;
using namespace an505;

text_part serial; // a static constructor, which start-up runs

// The timer's interrupt, and one that nothing raises.
constexpr unsigned timer_line = 3, other_line = 40;
void timer_in(std::uint32_t counts) noexcept {
  at(timer) = 0;
  at(timer_raised) = 1;
  at(timer_reload) = 0; // once
  at(timer_value) = counts;
  at(timer) = 1u | 1u << 3;
}
[[nodiscard]] bool timer_is_up() noexcept { return (at(timer_raised) & 1u) != 0; }

constexpr std::uint32_t set_pending = 0x100; // from nvic::base
void nvic(std::uint32_t what, unsigned line) noexcept {
  at(pico::nvic::base + what + 4 * (line / 32)) = 1u << (line % 32);
}
[[nodiscard]] bool is_pending(unsigned line) noexcept {
  return ((at(pico::nvic::base + set_pending + 4 * (line / 32)) >> (line % 32)) & 1u) != 0;
}
[[nodiscard]] bool is_masked() noexcept {
  std::uint32_t primask;
  asm volatile("mrs %0, primask" : "=r"(primask));
  return (primask & 1u) != 0;
}

bool good = true;
void expect(bool what, const char* text) noexcept {
  print("%s: %s\n", text, what ? "ok" : "WRONG");
  good = good && what;
}

// What the sleep of a pico2::computer rests on, on a real NVIC as QEMU has it.
[[maybe_unused]] void sleeps() noexcept {
  using pico::mapped_chip;
  expect(is_masked(), "interrupts are masked from the start");
  nvic(pico::nvic::enable, other_line);
  nvic(set_pending, other_line);
  mapped_chip::sleep(); // for ever, if this were not so
  expect(is_masked(), "one that came before the sleep ends it");
  nvic(pico::nvic::enable, timer_line);
  nvic(pico::nvic::clear_pending, other_line);
  timer_in(100'000);
  mapped_chip::sleep();
  expect(timer_is_up() && is_pending(timer_line), "one that comes in the sleep ends it");
  nvic(pico::nvic::clear_pending, timer_line);
  expect(is_pending(timer_line), "a line that is still up is pending again");
  mapped_chip::sleep();
  at(timer_raised) = 1;
  nvic(pico::nvic::clear_pending, timer_line);
  expect(!is_pending(timer_line), "and is not once its cause is gone");
  nvic(pico::nvic::disable, other_line);
  nvic(set_pending, other_line);
  timer_in(100'000);
  while (!timer_is_up())
    mapped_chip::sleep();
  expect(is_pending(other_line), "one that is not enabled does not end it for good");
}

volatile std::uint32_t loaded = 0x1234abcd; // .data
volatile std::uint32_t cleared;             // .bss

[[gnu::noinline, maybe_unused]] int fall(int depth) noexcept {
  volatile char room[256];
  room[0] = static_cast<char>(depth);
  return depth == 1'000'000 ? 0 : fall(depth + 1) + room[0];
}
[[maybe_unused]] vtr::task<int> twice(int n) { co_return 2 * n; }

// The levels of a list, as src/board.cpp reads them before a constructor has run. The computer is
// never started here: this board has no such chip.
volatile bool a_pico_2 = false;
[[maybe_unused]] void lists() noexcept {
  if (a_pico_2) {
    static pico::computer computer(pico::output<17, pico::high>, pico::output<18>);
    (void)computer.start();
  }
  expect(__pico2_lists_end - __pico2_lists_start == 1 && __pico2_lists_start[0].pins == 3u << 17 &&
             __pico2_lists_start[0].high == 1u << 17,
         "the start-up finds the list's levels");
}

// What a debugger leaves that goes to the entry without a reset: the processor as the program
// before had it, on another stack, with a timer and an interrupt that would end every sleep.
constexpr std::uintptr_t systick = 0xe000e010, icsr = 0xe000ed04, scr = 0xe000ed10,
                         cfsr = 0xe000ed28, mpu = 0xe000ed94;
[[maybe_unused]] void again() noexcept {
  volatile std::uint32_t* const been_here = __stack_bottom + 1; // nothing clears these two
  volatile std::uint32_t* const first_frame = __stack_bottom + 2;
  const auto here = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
  if (*been_here != begun_mark) {
    *been_here = begun_mark;
    *first_frame = here;
    at(systick + 4) = 100;
    at(systick) = 7;
    at(scr) = 4 | 2;
    at(mpu) = 5;
    nvic(pico::nvic::enable, other_line);
    nvic(set_pending, other_line);
    static std::uint32_t other_stack[64];
    asm volatile("msr psp, %0\n\t"
                 "msr control, %1\n\t"
                 "isb\n\t"
                 "b vtr_pico2_reset" ::"r"(other_stack + 64),
                 "r"(2));
  }
  std::uint32_t control, limit;
  asm volatile("mrs %0, control\n\tmrs %1, msplim" : "=r"(control), "=r"(limit));
  expect(control == 0 && limit == reinterpret_cast<std::uintptr_t>(__stack_bottom) &&
             here == *first_frame,
         "a second start has the main stack");
  expect((at(systick) & 3) == 0 && at(scr) == 0 && at(mpu) == 0, "and none of the first's timer");
  expect((at(icsr) & 1u << 26) == 0 && !is_pending(other_line), "nothing pends to end a sleep");
}

#if defined(VTR_CASE_kept) || defined(VTR_CASE_served) || defined(VTR_CASE_panicked) ||            \
    defined(VTR_CASE_faulty) || defined(VTR_CASE_failing) || defined(VTR_CASE_traced) ||           \
    defined(VTR_CASE_early_served)
// A part that goes on after the program's end, as `usb_text` does.
constinit bool is_over = false;
void over() noexcept {
  if (!is_over)
    to_uart("it is over\n", 11);
  is_over = true;
}
[[maybe_unused]] void serve() noexcept {
#if defined(VTR_CASE_served)
  static unsigned times = 0;
  if (++times == 3)
    vtr::cortex_m::semihosting_exit(is_over ? 33 : 35);
#endif
  to_uart("served\n", 7);
}
constexpr pico::after_end ends{&over, &serve};
#endif
#if defined(VTR_CASE_traced_task)
vtr::task<void> fails(int (*thrower)()) {
  (void)thrower();
  co_return;
}
#endif
#if defined(VTR_CASE_faulty) || defined(VTR_CASE_failing)
// The part is what is broken.
void broken(const char*, std::size_t) noexcept {
  to_uart("the part is asked\n", 18);
#if defined(VTR_CASE_faulty)
  asm volatile("udf #0");
#else
  vtr_panic_handler("the part panics", "", 0);
#endif
}
#endif
#if defined(VTR_CASE_kept)
// The end of a panic's words, where the watchdog would start the board anew.
void keep_and_start_anew(const char* text, std::size_t size) noexcept {
  to_uart(text, text[size - 1] == '\n' ? size - 1 : size); // whose line's end would end QEMU
  pico::mapped_chip::words().add({text, size});
  if (size == 1 && *text == '\n' && pico::mapped_chip::words().view().ends_with("failure\r\n"))
    asm volatile("b vtr_pico2_reset");
}
// Returns when the program before this one has left its words.
void leave_words() noexcept {
  volatile std::uint32_t* const been_here = __stack_bottom + 1;
  if (*been_here == begun_mark)
    return;
  *been_here = begun_mark;
  expect(!pico::mapped_chip::words().kept(), "no words in a fresh memory");
  pico::mapped_chip::go_on_after_end(&ends);
  pico::mapped_chip::words().begin(pico::mapped_chip::build());
  pico::console = keep_and_start_anew;
  vtr::platform::finish(1);
}
#endif

} // namespace

int vtr::platform::app_main() noexcept {
  expect(begun(), "an earlier program was ended");
  expect(loaded == 0x1234abcd && cleared == 0, "the variables have their first values after it");
  expect(frame_pool_bytes() > 400 * 1024, "the rest of the memory can be allocated");
#if defined(VTR_CASE_again)
  again();
  sleeps();
  vtr::cortex_m::semihosting_exit(good ? 33 : 35);
#elif defined(VTR_CASE_early)
  return 0; // it has ended before
#elif defined(VTR_CASE_ok)
  lists();
  sleeps();
  {
    auto work = twice(4);
    expect(static_cast<bool>(work.valid()), "a task has its memory");
  }
  print("start-up %s\n", good ? "ok" : "WRONG");
  vtr::cortex_m::semihosting_exit(good ? 33 : 35);
#elif defined(VTR_CASE_uncaught)
  int (*volatile thrower)() = [] -> int {
    vtr::raise<vtr::io_failure>(pico::start_error::crystal);
  };
  return thrower();
#elif defined(VTR_CASE_overflow)
  int (*volatile call)(int) noexcept = fall;
  return call(0);
#elif defined(VTR_CASE_fault)
  asm volatile("udf #0");
  return 0;
#elif defined(VTR_CASE_unmasked)
  nvic(pico::nvic::enable, other_line);
  nvic(set_pending, other_line);
  asm volatile("cpsie i\n\tisb");
  return 0;
#elif defined(VTR_CASE_failed)
  return 1;
#elif defined(VTR_CASE_ended)
  an505::end_is_good = true;
  return 0;
#elif defined(VTR_CASE_served)
  pico::mapped_chip::go_on_after_end(&ends);
  return 0;
#elif defined(VTR_CASE_panicked)
  an505::panic_is_the_end = false;
  pico::mapped_chip::go_on_after_end(&ends);
  vtr_panic_handler("the program's own", "", 0);
#elif defined(VTR_CASE_faulty) || defined(VTR_CASE_failing)
  pico::mapped_chip::go_on_after_end(&ends);
  pico::console = broken;
  vtr_panic_handler("the program's own", "", 0);
#elif defined(VTR_CASE_traced)
  pico::mapped_chip::go_on_after_end(&ends);
  vtr::throw_trace::print_uncaught();
  int (*volatile thrower)() = [] -> int {
    vtr::raise<vtr::io_failure>(pico::start_error::crystal);
  };
#if defined(VTR_CASE_traced_task)
  (void)vtr::start_detached(fails(thrower), nullptr, "fails");
#endif
  return thrower();
#elif defined(VTR_CASE_early_served)
  pico::mapped_chip::go_on_after_end(&ends); // it has ended before
  return 0;
#elif defined(VTR_CASE_kept)
  leave_words();
  expect(pico::mapped_chip::words().kept() &&
             pico::mapped_chip::words().view() ==
                 "[said before the board started anew:]\r\n"
                 "\r\nvtr panic: the program ended with a failure\r\n",
         "the words of the program before are here");
  print("build %x\n", static_cast<unsigned>(pico::mapped_chip::build()));
  vtr::cortex_m::semihosting_exit(good ? 33 : 35);
#endif
}
