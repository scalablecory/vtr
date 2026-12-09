// A small printf-style formatter for consoles without a C library: the machine backends'
// serial consoles (hal/x86_64, hal/aarch64) and their `format` into a buffer. Generic over
// the sink, a callable taking one char; it allocates nothing and uses no floating point.
//
// Conversions: %d %i %u %x %X %s %c %p %%, with the flags '0' and '-', a width, and the
// lengths hh h l ll z j t (l, ll, z, j and t read 64 bits, LP64; h and hh read an int and
// narrow it, as printf does). An unknown conversion is written as is, after its '%'.
#pragma once

#include <cstdarg>
#include <cstdint>

namespace vtr::printf_detail {

template <class Sink>
void emit_number(Sink& s, unsigned long long v, unsigned base, bool upper, bool negative, int width,
                 bool zero, bool left) noexcept {
  char buf[24];
  int n = 0;
  const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  do {
    buf[n++] = digits[v % base];
    v /= base;
  } while (v);
  const int total = n + (negative ? 1 : 0);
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

} // namespace vtr::printf_detail

namespace vtr {

// Formats `f` with the arguments in `ap` into `s`, one char at a time.
template <class Sink>
void vprintf_to(Sink& s, const char* f, va_list ap) noexcept {
  using printf_detail::emit_number;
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
      const unsigned long long m =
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

// A sink writing into out[0, cap - 1) and counting every char (the snprintf contract:
// `terminate` writes the NUL; `len` is the full length).
struct buffer_sink {
  char* out;
  std::size_t cap;
  std::size_t len = 0;
  void operator()(char c) noexcept {
    if (out && len + 1 < cap)
      out[len] = c;
    ++len;
  }
  void terminate() noexcept {
    if (out && cap)
      out[len < cap ? len : cap - 1] = '\0';
  }
};

} // namespace vtr
