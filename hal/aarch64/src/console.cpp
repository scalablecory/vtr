// The PL011 serial console; formatting is vtr/core/printf.hpp's.
#include <new>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/arm/pl011.hpp>
#include <vtr/core/printf.hpp>

namespace vtr::aarch64 {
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
} // namespace

void console_init(std::uint64_t pl011) noexcept {
  if (!pl011)
    return;
  board = nullptr;
  uart = new (uart_storage) uart_type(regs::mmio_bus<>(static_cast<std::uintptr_t>(pl011)));
  uart->init();
}
void console_init(console_put put) noexcept { board = put; }

void write(const char* str, std::size_t n) noexcept {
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
