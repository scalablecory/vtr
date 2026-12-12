#include "config.hpp"
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 65536)
    return 0;
  std::array<wav_app::band, 64> bands{};
  (void)wav_app::parse({reinterpret_cast<const char*>(data), size}, bands);
  return 0;
}
