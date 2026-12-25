// Reads what the GPSDO HAT sent over SPI, and says how good its clock is this second.
#include <array>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

// In the place of the board: one second's record, among idle bytes.
void transfer(std::span<std::byte> out) {
  hatproto::epoch second{.tai_seconds = 1'797'000'037, .mode = hatproto::mode::holdover};
  second.time_sigma = 6 * hatproto::scaled_ns_per_ns;
  if (!hatproto::encode_frame(out.subspan(20), 41, second))
    std::puts("no room for the record");
}

int main() {
  hatproto::frame_decoder decoder; // one for as long as the link is up
  std::array<std::byte, 256> buffer{};
  transfer(buffer); // here you read your SPI

  std::span<const std::byte> bytes = buffer;
  while (const auto frame = decoder.next(bytes)) {
    const auto second = frame->as<hatproto::epoch>();
    if (!second)
      continue; // another kind of record, or one that makes no sense
    std::printf("%s TAI: %s, good to %.0f ns; %s from GPS\n",
                timebase::format_tai(second->time()).c_str(), describe(second->mode),
                second->good_to().ns(), second->gnss_pulse() ? "a pulse" : "no pulse");
  }
}
