// What compiled code calls of a C library, for a program that has none (decision 0265): the
// compiler makes calls of memcpy, memmove, memset and memcmp out of ordinary code, and the C++
// library's headers call strlen, memchr and bcmp.
//
// A program does not call these. It links `vtr::c-functions`, which on a machine without an
// operating system defines the seven names with them (src/functions.cpp), and std::terminate as a
// panic (src/terminate.cpp). They are here so that a test on any machine reaches them.
//
// A word at a time, on any processor: where a word may not lie at any address, the compiler makes
// byte loads of it. The contracts are C's (ISO C 7.26), but that pointers may be null for a size
// of 0.
#pragma once

#include <cstddef>
#include <cstdint>

namespace vtr::c_functions {

namespace detail {
// A word at any address, over bytes of any type.
using word [[gnu::may_alias, gnu::aligned(1)]] = std::size_t;
inline constexpr std::size_t word_bytes = sizeof(std::size_t);
} // namespace detail

// memcpy. The two may also overlap if `to` comes first.
inline void* copy(void* to, const void* from, std::size_t size) noexcept {
  auto* out = static_cast<unsigned char*>(to);
  const auto* in = static_cast<const unsigned char*>(from);
  for (; size >= detail::word_bytes; size -= detail::word_bytes) {
    *reinterpret_cast<detail::word*>(out) = *reinterpret_cast<const detail::word*>(in);
    out += detail::word_bytes;
    in += detail::word_bytes;
  }
  for (; size != 0; --size)
    *out++ = *in++;
  return to;
}

// memmove.
inline void* move(void* to, const void* from, std::size_t size) noexcept {
  if (reinterpret_cast<std::uintptr_t>(to) <= reinterpret_cast<std::uintptr_t>(from))
    return copy(to, from, size);
  // From the end: what is written has been read.
  auto* out = static_cast<unsigned char*>(to) + size;
  const auto* in = static_cast<const unsigned char*>(from) + size;
  for (; size >= detail::word_bytes; size -= detail::word_bytes) {
    out -= detail::word_bytes;
    in -= detail::word_bytes;
    *reinterpret_cast<detail::word*>(out) = *reinterpret_cast<const detail::word*>(in);
  }
  for (; size != 0; --size)
    *--out = *--in;
  return to;
}

// memset.
inline void* fill(void* to, int value, std::size_t size) noexcept {
  const auto byte = static_cast<unsigned char>(value);
  const std::size_t bytes = ~std::size_t{0} / 0xff * byte; // the byte in each place
  auto* out = static_cast<unsigned char*>(to);
  for (; size >= detail::word_bytes; size -= detail::word_bytes) {
    *reinterpret_cast<detail::word*>(out) = bytes;
    out += detail::word_bytes;
  }
  for (; size != 0; --size)
    *out++ = byte;
  return to;
}

// memcmp, and bcmp.
inline int compare(const void* left, const void* right, std::size_t size) noexcept {
  const auto* a = static_cast<const unsigned char*>(left);
  const auto* b = static_cast<const unsigned char*>(right);
  // Words only while they are the same: the bytes say which one is less.
  while (size >= detail::word_bytes &&
         *reinterpret_cast<const detail::word*>(a) == *reinterpret_cast<const detail::word*>(b)) {
    a += detail::word_bytes;
    b += detail::word_bytes;
    size -= detail::word_bytes;
  }
  for (; size != 0; --size, ++a, ++b)
    if (*a != *b)
      return *a < *b ? -1 : 1;
  return 0;
}

// memchr.
inline void* find(const void* in, int value, std::size_t size) noexcept {
  const auto* at = static_cast<const unsigned char*>(in);
  for (; size != 0; --size, ++at)
    if (*at == static_cast<unsigned char>(value))
      return const_cast<unsigned char*>(at);
  return nullptr;
}

// strlen.
inline std::size_t length(const char* text) noexcept {
  std::size_t size = 0;
  while (text[size] != '\0')
    ++size;
  return size;
}

} // namespace vtr::c_functions
