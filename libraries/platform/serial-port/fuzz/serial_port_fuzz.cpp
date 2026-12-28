// Fuzz target: what comes from the wire, with flaws and looks of the loop at any place, against the
// model of serial_port_check.hpp.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "serial_port_check.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!serial_port_check::check(std::span(data, size)).wrong.empty())
    std::abort();
  return 0;
}
