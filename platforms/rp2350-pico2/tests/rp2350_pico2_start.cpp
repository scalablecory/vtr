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

#include "an505.hpp"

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

} // namespace

int vtr::platform::app_main() noexcept {
  expect(begun(), "an earlier program was ended");
  expect(loaded == 0x1234abcd && cleared == 0, "the variables have their first values after it");
  expect(frame_pool_bytes() > 400 * 1024, "the rest of the memory can be allocated");
#if defined(VTR_CASE_ok)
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
#endif
}
