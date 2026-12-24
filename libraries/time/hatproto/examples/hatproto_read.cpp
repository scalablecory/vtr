// Reads what the GPSDO HAT sent over SPI, and says how good its clock is this second.
#include <array>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>

namespace hatproto = vtr::hatproto;

// In the place of the board: one second's record, among idle bytes.
void transfer(std::span<std::byte> out) {
  hatproto::epoch second{.tai_seconds = 1'797'000'037, .mode = hatproto::mode::holdover};
  second.time_uncertainty = 12 * hatproto::scaled_ns_per_ns;
  if (!hatproto::encode_frame(out.subspan(20), 41, second))
    std::puts("no room for the record");
}

int main() {
  hatproto::frame_decoder decoder; // one for as long as the link is up
  std::array<std::byte, 256> buffer{};
  transfer(buffer); // here you read your SPI

  std::span<const std::byte> bytes = buffer;
  while (const auto frame = decoder.next(bytes)) {
    hatproto::epoch second;
    if (frame->type != hatproto::frame_type::epoch || !hatproto::decode(frame->payload, second))
      continue; // another kind of record, or one that makes no sense
    const double ns = 1.0 / hatproto::scaled_ns_per_ns;
    const char* modes[] = {"warming up", "closing in", "locked", "on its own", "coming back"};
    std::printf("TAI %lld: %s, good to %.0f ns; %s from GPS\n",
                static_cast<long long>(second.tai_seconds), modes[int(second.mode)],
                double(second.time_uncertainty) * ns,
                second.edges & hatproto::edge::gnss ? "a pulse" : "no pulse");
  }
}
