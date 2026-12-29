// Fuzz target: what a computer sends to a program that reads what is typed, at any moment of an
// opening, with and without an echo, against the checks of usb_device_typing_check.hpp.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "usb_device_typing_check.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!usb_device_typing_check::check(std::span(data, size)).wrong.empty())
    std::abort();
  return 0;
}
