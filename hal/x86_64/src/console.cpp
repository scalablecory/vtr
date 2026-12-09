// COM1 serial console and a small printf-style formatter.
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

// Formats into `out` (cap bytes; none with format(nullptr, 0), the size query), or to the
// serial port when `serial`.
struct sink {
  char* out;
  std::size_t cap;
  bool serial = false;
  std::size_t len = 0;
  void operator()(char c) noexcept {
    if (!serial) {
      if (out && len + 1 < cap)
        out[len] = c;
    } else {
      if (c == '\n')
        put('\r');
      put(c);
    }
    ++len;
  }
};

void emit_number(sink& s, unsigned long long v, unsigned base, bool upper, bool negative, int width,
                 bool zero, bool left) noexcept {
  char buf[24];
  int n = 0;
  const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  do {
    buf[n++] = digits[v % base];
    v /= base;
  } while (v);
  int total = n + (negative ? 1 : 0);
  if (!left && !zero)
    for (int i = total; i < width; ++i)
      s(' ');
  if (negative)
    s('-');
  if (!left && zero)
    for (int i = total; i < width; ++i)
      s('0');
  while (n)
    s(buf[--n]);
  if (left)
    for (int i = total; i < width; ++i)
      s(' ');
}

void run(sink& s, const char* f, va_list ap) noexcept {
  for (; *f; ++f) {
    if (*f != '%') {
      s(*f);
      continue;
    }
    ++f;
    bool zero = false, left = false;
    for (;; ++f) {
      if (*f == '0')
        zero = true;
      else if (*f == '-')
        left = true;
      else
        break;
    }
    int width = 0;
    while (*f >= '0' && *f <= '9')
      width = width * 10 + (*f++ - '0');
    // Length: l, ll, z, j and t take 64 bits here (LP64); h and hh read an int (promoted)
    // and narrow it, as printf does.
    int lng = 0, narrow = 0;
    while (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't' || *f == 'h') {
      if (*f == 'h')
        ++narrow;
      else
        lng = *f == 'l' ? lng + 1 : 2;
      ++f;
    }
    auto uarg = [&]() -> unsigned long long {
      const unsigned long long v = lng >= 2   ? va_arg(ap, unsigned long long)
                                   : lng == 1 ? va_arg(ap, unsigned long)
                                              : va_arg(ap, unsigned);
      return lng           ? v
             : narrow >= 2 ? static_cast<unsigned char>(v)
             : narrow      ? static_cast<unsigned short>(v)
                           : v;
    };
    switch (*f) {
    case 'd':
    case 'i': {
      long long v = lng >= 2   ? va_arg(ap, long long)
                    : lng == 1 ? va_arg(ap, long)
                               : va_arg(ap, int);
      if (!lng && narrow)
        v = narrow >= 2 ? static_cast<signed char>(v) : static_cast<short>(v);
      unsigned long long m =
          v < 0 ? 0ull - static_cast<unsigned long long>(v) : static_cast<unsigned long long>(v);
      emit_number(s, m, 10, false, v < 0, width, zero, left);
      break;
    }
    case 'u':
      emit_number(s, uarg(), 10, false, false, width, zero, left);
      break;
    case 'x':
      emit_number(s, uarg(), 16, false, false, width, zero, left);
      break;
    case 'X':
      emit_number(s, uarg(), 16, true, false, width, zero, left);
      break;
    case 'p':
      s('0');
      s('x');
      emit_number(s, reinterpret_cast<std::uintptr_t>(va_arg(ap, void*)), 16, false, false, 0,
                  false, false);
      break;
    case 'c':
      s(static_cast<char>(va_arg(ap, int)));
      break;
    case 's': {
      const char* str = va_arg(ap, const char*);
      if (!str)
        str = "(null)";
      int n = 0;
      while (str[n])
        ++n;
      if (!left)
        for (int i = n; i < width; ++i)
          s(' ');
      for (int i = 0; i < n; ++i)
        s(str[i]);
      if (left)
        for (int i = n; i < width; ++i)
          s(' ');
      break;
    }
    case '%':
      s('%');
      break;
    case '\0':
      return;
    default:
      s('%');
      s(*f);
    }
  }
}
} // namespace

void console_init() noexcept { serial_init(); }

void write(const char* str, std::size_t n) noexcept {
  if (!serial_ready)
    serial_init();
  for (std::size_t i = 0; i < n; ++i) {
    if (str[i] == '\n')
      put('\r');
    put(str[i]);
  }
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
  sink s{nullptr, 0, true};
  run(s, fmt, ap);
}
void print(const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  vprint(fmt, ap);
  va_end(ap);
}
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept {
  sink s{out, n};
  run(s, fmt, ap);
  if (out && n)
    out[s.len < n ? s.len : n - 1] = '\0';
  return s.len < n ? s.len : (n ? n - 1 : 0);
}
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  std::size_t r = vformat(out, n, fmt, ap);
  va_end(ap);
  return r;
}

} // namespace vtr::x86_64
