// The C functions by their names (c_functions.hpp), for a program without an operating system.
//
// Each has the code in itself and calls none of the others, itself above all: the compiler would
// make memcpy out of the loop in memcpy, so CMakeLists.txt forbids it that, and
// tests/no_calls.py reads the object code. Weak: a program or platform that has its own keeps it.
#include <cstddef>
#include <vtr/c_functions/c_functions.hpp>

namespace functions = vtr::c_functions;

extern "C" {

[[gnu::weak]] void* memcpy(void* to, const void* from, std::size_t size) {
  return functions::copy(to, from, size);
}
[[gnu::weak]] void* memmove(void* to, const void* from, std::size_t size) {
  return functions::move(to, from, size);
}
[[gnu::weak]] void* memset(void* to, int value, std::size_t size) {
  return functions::fill(to, value, size);
}
[[gnu::weak]] int memcmp(const void* left, const void* right, std::size_t size) {
  return functions::compare(left, right, size);
}
[[gnu::weak]] int bcmp(const void* left, const void* right, std::size_t size) {
  return functions::compare(left, right, size);
}
[[gnu::weak]] std::size_t strlen(const char* text) { return functions::length(text); }
// <cstring>, which is not here, declares it twice, and neither time so.
[[gnu::weak]] void* memchr(const void* in, int value, std::size_t size) {
  return functions::find(in, value, size);
}

} // extern "C"
