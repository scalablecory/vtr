// Whatever a server says and whenever, the plan of ntp::ask ends in time and says nothing odd.
#include "play.hpp"

#include <vtr/core/panic.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto end = vtr::ntp::fuzzing::play(std::as_bytes(std::span(data, size)));
  if (end.wrong != nullptr)
    vtr::panic(end.wrong);
  return 0;
}
