// The PL011 serial console; formatting is vtr/core/printf.hpp's.
#include "core_setup.hpp"

#include <atomic>
#include <new>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/arm/pl011.hpp>
#include <vtr/core/printf.hpp>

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
uart_type* uart = nullptr;   // nullptr until console_init: output goes nowhere
console_put board = nullptr; // a board's UART, when the console is not a PL011

struct serial_sink {
  void operator()(char c) noexcept {
    if (board) {
      if (c == '\n')
        board('\r');
      board(c);
      return;
    }
    if (!uart)
      return;
    if (c == '\n')
      uart->put('\r');
    uart->put(c);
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
} // namespace

std::size_t write_some(const char* str, std::size_t n) noexcept {
  [[maybe_unused]] const console_hold hold;
  if (board || !uart) { // a board's UART has no form that does not wait; no UART: nowhere
    serial_sink s;
    for (std::size_t i = 0; i < n; ++i)
      if (str[i] != '\r')
        s(str[i]);
    return n;
  }
  const std::size_t took = uart->put_some(str, n);
  if (took != 0)
    paced_line_open = str[took - 1] != '\n';
  return took;
}
bool paced_line_unfinished() noexcept { return paced_line_open; }

void console_init(std::uint64_t pl011) noexcept {
  if (!pl011)
    return;
  board = nullptr;
  uart = new (uart_storage) uart_type(regs::mmio_bus<>(static_cast<std::uintptr_t>(pl011)));
  uart->init();
}
void console_init(console_put put) noexcept { board = put; }

void write(const char* str, std::size_t n) noexcept {
  [[maybe_unused]] const console_hold hold;
  if (paced_line_open)
    end_paced_line();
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
  if (paced_line_open)
    end_paced_line();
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
