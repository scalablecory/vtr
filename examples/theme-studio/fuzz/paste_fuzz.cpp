// Fuzzes studio::read_snippet with a text that somebody pastes: check_paste.hpp says what must
// hold.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "check_paste.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!check_paste({reinterpret_cast<const char*>(data), size}).empty())
    std::abort();
  return 0;
}
