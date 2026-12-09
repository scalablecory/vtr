// COM1 serial console; formatting is vtr/core/printf.hpp's, shared with the other machines.
#include <vtr/core/printf.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::x86_64 {
namespace {
constexpr std::uint16_t com1 = 0x3f8;
bool serial_ready = false;

void serial_init() noexcept {
  cpu::outb(com1 + 1, 0x00); // no interrupts
  cpu::outb(com1 + 3, 0x80); // DLAB
  cpu::outb(com1 + 0, 0x01); // 115200 baud
  cpu::outb(com1 + 1, 0x00);
  cpu::outb(com1 + 3, 0x03); // 8N1
  cpu::outb(com1 + 2, 0xc7); // FIFO on, clear, 14-byte threshold
  cpu::outb(com1 + 4, 0x03); // DTR, RTS
  serial_ready = true;
}
void put(char c) noexcept {
  for (int spin = 0; !(cpu::inb(com1 + 5) & 0x20) && spin < 100000; ++spin)
    cpu::pause();
  cpu::outb(com1, static_cast<std::uint8_t>(c));
}
struct serial_sink {
  void operator()(char c) noexcept {
    if (c == '\n')
      put('\r');
    put(c);
  }
};
} // namespace

void console_init() noexcept { serial_init(); }

void write(const char* str, std::size_t n) noexcept {
  if (!serial_ready)
    serial_init();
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
  if (!serial_ready)
    serial_init();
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

} // namespace vtr::x86_64
