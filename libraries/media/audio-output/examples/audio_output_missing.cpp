#include <cstdio>
#include <vtr/audio_output/testing/simulated_output.hpp>

int main() {
  vtr::audio_output::testing::simulated_output endpoint({.available = false});
  const auto opened = endpoint.open({});
  // guide: no_device
  if (!opened && opened.error() == vtr::audio_output::open_outcome::no_device) {
    std::puts("No output device; keep mixing until one is available.");
    return 0;
  }
  // guide: end
  return 1;
}
