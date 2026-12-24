// What compiled code calls in a program that has no C library and no platform of vtr's under it.
// Compile this file with -fno-builtin, or a compiler makes a loop into a call of itself.
#include <cstddef>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/x86_64.hpp>

extern "C" void* memcpy(void* to, const void* from, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i)
    static_cast<char*>(to)[i] = static_cast<const char*>(from)[i];
  return to;
}

extern "C" void* memmove(void* to, const void* from, std::size_t size) {
  if (to <= from)
    return memcpy(to, from, size);
  while (size-- > 0) // backwards, as the two may overlap
    static_cast<char*>(to)[size] = static_cast<const char*>(from)[size];
  return to;
}

extern "C" void* memset(void* to, int value, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i)
    static_cast<char*>(to)[i] = static_cast<char>(value);
  return to;
}

extern "C" int memcmp(const void* a, const void* b, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i) {
    const int difference =
        static_cast<const unsigned char*>(a)[i] - static_cast<const unsigned char*>(b)[i];
    if (difference != 0)
      return difference;
  }
  return 0;
}

extern "C" std::size_t strlen(const char* text) {
  std::size_t size = 0;
  while (text[size] != '\0')
    ++size;
  return size;
}

extern "C" unsigned vtr_cpu_index() noexcept { return 0; } // this program has one processor

// Where every failed check of vtr's ends.
extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char*,
                                               unsigned) noexcept {
  vtr::x86_64::print("stopped: %s\n", message);
  for (;;)
    vtr::x86_64::cpu::pause();
}

namespace std {
void terminate() noexcept { vtr_panic_handler("an exception that nobody caught", "", 0); }
} // namespace std
