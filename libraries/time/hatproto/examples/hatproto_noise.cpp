// Sends ten thousand records over a wire that spoils one byte in a thousand, in pieces of any size,
// and counts how many arrive and how many arrive wrong.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <span>
#include <vector>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>

namespace hatproto = vtr::hatproto;

int main() {
  // guide: noise
  std::mt19937 random{1};
  std::vector<std::byte> wire;
  for (std::uint16_t i = 0; i < 10000; ++i) {
    hatproto::epoch second;
    second.tai_seconds = 1'797'000'000 + i;
    std::array<std::byte, hatproto::max_frame> frame;
    const auto size = hatproto::encode_frame(frame, i, second);
    if (!size)
      return 1;
    wire.insert(wire.end(), frame.begin(), frame.begin() + std::ptrdiff_t(*size));
  }
  for (std::byte& one : wire)
    if (random() % 1000 == 0)
      one ^= std::byte(1 + random() % 255);

  hatproto::frame_decoder decoder;
  int right = 0, wrong = 0;
  for (std::span<const std::byte> left = wire; !left.empty();) {
    auto piece = left.first(std::min<std::size_t>(left.size(), 1 + random() % 100));
    left = left.subspan(piece.size());
    while (const auto frame = decoder.next(piece)) {
      hatproto::epoch second;
      const bool good = hatproto::decode(frame->payload, second).has_value() &&
                        second.tai_seconds == 1'797'000'000 + frame->seq;
      ++(good ? right : wrong);
    }
  }
  std::printf("%d of 10000 arrive, %d of them wrong; %llu failed the checksum\n", right + wrong,
              wrong, static_cast<unsigned long long>(decoder.counters().bad_crc));
  // guide: end
}
