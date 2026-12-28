// What a panic says, for this platform's two ends of a program (src/runtime.cpp and
// src/serving.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/platform/platform.hpp>

namespace vtr::platform::detail {

// runtime.cpp: text without print, which a program that prints nothing does not link.
void say(const char* text) noexcept;
void say_hex(std::uint32_t value) noexcept;

inline void say_panic(const char* message, const char* file, unsigned line) noexcept {
  say("\nvtr panic: ");
  say(message);
  if (line != 0) {
    char digits[10];
    std::size_t first = sizeof digits;
    for (; line != 0; line /= 10)
      digits[--first] = static_cast<char>('0' + line % 10);
    say(" (");
    say(file);
    say(":");
    write(digits + first, sizeof digits - first);
    say(")");
  }
  say("\n");
}

} // namespace vtr::platform::detail
