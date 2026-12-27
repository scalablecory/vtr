// A program with no operating system and no C library: ordinary code, which calls one all the same.
#include <array>
#include <cstdint>
#include <string_view>

// The compiler clears `out` with a call of memset, and copies it with one of memcpy.
struct message {
  std::array<char, 500> text;
  std::uint32_t size;
};
message greet(std::string_view name) {
  message out{};
  for (const char c : name.substr(0, out.text.size()))
    out.text[out.size++] = c;
  return out;
}

// The C++ library compares with memcmp, or bcmp.
bool known(std::string_view name) { return name == "vtr" || name == "stick"; }

// Yours to say: what a failed check does, and an exception that nobody catches. Here it stops.
extern "C" [[noreturn]] void vtr_panic_handler(const char*, const char*, unsigned) noexcept {
  for (;;) {
  }
}
