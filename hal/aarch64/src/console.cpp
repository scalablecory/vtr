// The serial console, on a PL011 or a board's UART; formatting is vtr/core/printf.hpp's.
#include "core_setup.hpp"

#include <atomic>
#include <new>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/arm/pl011.hpp>
#include <vtr/core/printf.hpp>
#include <vtr/machine/serial_line.hpp>

namespace vtr::aarch64 {
namespace detail {
// Once other cores run, one write or print at a time goes to the wire, so that two cores'
// lines do not interleave character by character (as hal/x86_64's console; 2026-12-13).
namespace {
bool console_shared = false; // set by start_cores before the first other core runs
constexpr unsigned no_owner = ~0u;
std::atomic<unsigned> console_owner{no_owner};
} // namespace
void share_console() noexcept { console_shared = true; }
} // namespace detail
namespace {
// Holds the console for one write or print. A core that faults while printing prints its
// report through its own hold, and a core that waits longer than any line takes prints
// anyway: a core that died holding the console must not silence another's panic.
class console_hold {
public:
  console_hold() noexcept {
    if (!detail::console_shared)
      return;
    const unsigned me = this_core();
    if (detail::console_owner.load(std::memory_order_relaxed) == me)
      return;
    for (std::uint32_t spin = 0; spin < (1u << 24); ++spin) {
      unsigned expected = detail::no_owner;
      if (detail::console_owner.compare_exchange_weak(expected, me, std::memory_order_acquire,
                                                      std::memory_order_relaxed)) {
        held_ = true;
        return;
      }
      asm volatile("yield");
    }
  }
  ~console_hold() {
    if (held_)
      detail::console_owner.store(detail::no_owner, std::memory_order_release);
  }
  console_hold(const console_hold&) = delete;
  console_hold& operator=(const console_hold&) = delete;

private:
  bool held_ = false;
};
} // namespace

namespace {
using uart_type = arm::pl011::uart<regs::mmio_bus<>>;
alignas(uart_type) std::byte uart_storage[sizeof(uart_type)];
uart_type* uart = nullptr; // nullptr until console_init: output goes nowhere
board_console board{};     // a board's UART, when the console is not a PL011

// Called only once one of the two is there: until then nothing is put on the line.
struct uart_port {
  static bool room() noexcept { return board.room ? board.room() : uart->room(); }
  static void send(std::uint8_t c) noexcept {
    if (board.room)
      board.send(static_cast<char>(c));
    else
      uart->send(static_cast<char>(c));
  }
  static std::uint64_t ticks() noexcept { return cpu::counter(); }
  static std::uint64_t stall_ticks() noexcept { // 100 ms
    const std::uint64_t hz = cpu::counter_hz(); // 0 if the firmware set none: setup panics
    return hz ? hz / 10 : 10'000'000;
  }
  static void pause() noexcept { asm volatile("yield"); }
};
constinit machine::serial_line<uart_port> line;

struct serial_sink {
  void operator()(char c) noexcept {
    if (board.room || uart)
      line.put(c);
  }
};

// A line write_some began and has not finished: set and cleared by write_some; write and
// vprint end it with a newline before their own text.
bool paced_line_open = false;

// Ends the line write_some left open (its print finds it closed: one call deep). Through
// print, which every image links, so an image that never paces links nothing more for it.
[[gnu::noinline]] void end_paced_line() noexcept {
  paced_line_open = false;
  print("\n");
}

// Says what a stall lost, now that the UART takes text again: print finds no stall then.
[[gnu::noinline]] void tell_lost(std::uint64_t lost) noexcept {
  print("\nvtr: console: %llu characters lost\n", static_cast<unsigned long long>(lost));
  line.not_told(lost);
}
void begin_text() noexcept {
  if (const std::uint64_t lost = line.begin()) [[unlikely]]
    tell_lost(lost);
  if (paced_line_open)
    end_paced_line();
}

// uart::put_some on a board's UART.
std::size_t board_some(const char* str, std::size_t n) noexcept {
  std::size_t i = 0;
  for (; i < n && board.room(); ++i)
    board.send(str[i]);
  return i;
}
} // namespace

void console_try_again() noexcept { line.try_again(); }

std::size_t write_some(const char* str, std::size_t n) noexcept {
  [[maybe_unused]] const console_hold hold;
  if (!board.room && !uart)
    return n;
  const std::size_t took = board.room ? board_some(str, n) : uart->put_some(str, n);
  if (took != 0)
    paced_line_open = str[took - 1] != '\n';
  return took;
}
bool paced_line_unfinished() noexcept { return paced_line_open; }

void console_init(std::uint64_t pl011) noexcept {
  if (!pl011)
    return;
  board = {};
  uart = new (uart_storage) uart_type(regs::mmio_bus<>(static_cast<std::uintptr_t>(pl011)));
  uart->init();
}
void console_init(board_console console) noexcept { board = console; }

void write(const char* str, std::size_t n) noexcept {
  [[maybe_unused]] const console_hold hold;
  begin_text();
  serial_sink s;
  for (std::size_t i = 0; i < n; ++i)
    s(str[i]);
}
void write(const char* str) noexcept {
  std::size_t n = 0;
  while (str[n])
    ++n;
  write(str, n);
}
void vprint(const char* fmt, va_list ap) noexcept {
  [[maybe_unused]] const console_hold hold;
  begin_text();
  serial_sink s;
  vprintf_to(s, fmt, ap);
}
void print(const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  vprint(fmt, ap);
  va_end(ap);
}
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept {
  buffer_sink s{out, n};
  vprintf_to(s, fmt, ap);
  s.terminate();
  return s.len < n ? s.len : (n ? n - 1 : 0);
}
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  const std::size_t r = vformat(out, n, fmt, ap);
  va_end(ap);
  return r;
}

} // namespace vtr::aarch64
