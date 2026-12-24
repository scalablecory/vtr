// Receives a very small photo in three packets, and saves it without putting it together.
#include "photo.hpp"

#include <cstdio>

using namespace std::string_view_literals;

int main() {
  // guide: use
  incoming_photo photo;
  for (const auto bytes : {"\0\0"sv, "\0\26a boat"sv, " on a small lake"sv}) { // \26 is 22
    vtr::lease arrived = packet(bytes);
    if (!photo.add(arrived))
      return 1; // cut into too many packets
  }
  if (photo.complete())
    photo.save([](std::span<const std::byte> piece) {
      std::printf("[%.*s]", static_cast<int>(piece.size()),
                  reinterpret_cast<const char*>(piece.data()));
    });
  std::printf(" saved, %d packets still in use\n", packets_out);
  // guide: end
}
