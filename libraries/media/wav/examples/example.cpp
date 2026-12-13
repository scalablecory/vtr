#include <array>
#include <vtr/wav/wav.hpp>
int main() {
  std::array<std::byte, 80> bytes{};
  auto n = vtr::wav::write_header({vtr::wav::format::pcm_s16, 1, 48000}, 0, bytes);
  vtr::wav::reader r;
  return n && r.feed(std::span(bytes).first(*n)) && r.ready() ? 0 : 1;
}
