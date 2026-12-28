// Fuzz target: what a host sends, whole requests and pieces of them, over a cable that loses
// packets, against the checks of usb_device_check.hpp.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "usb_device_check.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!usb_device_check::check(std::span(data, size)).wrong.empty())
    std::abort();
  return 0;
}
