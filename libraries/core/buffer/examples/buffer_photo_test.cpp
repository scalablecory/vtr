// Tests the photo: the same bytes, cut at every pair of places, and in too many packets.
#include "photo.hpp"

#include <cstdio>
#include <string>

using namespace std::string_view_literals;

constexpr std::string_view message = "\0\0\0\6a boat"sv;

// guide: cuts
// What is saved when the packets end at these two places. Some packets are then empty.
std::string saved(std::size_t first, std::size_t second) {
  incoming_photo photo;
  for (const auto bytes :
       {message.substr(0, first), message.substr(first, second - first), message.substr(second)}) {
    vtr::lease arrived = packet(bytes);
    if (!photo.add(arrived))
      return "refused";
  }
  std::string all;
  if (photo.complete())
    photo.save([&](std::span<const std::byte> piece) {
      all.append(reinterpret_cast<const char*>(piece.data()), piece.size());
    });
  return all;
}
// guide: end

int main() {
  // guide: run
  int right = 0;
  int tried = 0;
  for (std::size_t second = 0; second <= message.size(); ++second)
    for (std::size_t first = 0; first <= second; ++first, ++tried)
      right += saved(first, second) == "a boat";
  std::printf("%d of %d right, %d packets left over\n", right, tried, packets_out);

  incoming_photo photo; // one letter to a packet
  int taken = 0;
  vtr::lease next = packet(message.substr(0, 1));
  while (photo.add(next))
    next = packet(message.substr(static_cast<std::size_t>(++taken), 1));
  std::printf("took %d packets; complete: %s; the next is still mine: %d byte\n", taken,
              photo.complete() ? "yes" : "no", static_cast<int>(next.size()));
  // guide: end
}
