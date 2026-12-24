// Fuzzes what reads whole packets: carried_by and parse_echo, and the reassembler of each family
// with small buffers and time that moves on. The input is a list of packets, each behind a byte
// with its length and one with the seconds before it. What comes out must be a packet that reads
// back, and an echo that is written again must be the same message.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/ip/echo.hpp>
#include <vtr/ip/reassembler.hpp>

namespace {
using namespace vtr;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

template <class Parsed>
void look(const Parsed& packet) {
  const auto got = ip::parse_echo(packet, ip::verify::no);
  if (!got)
    return;
  std::vector<std::byte> room(got->data.size() + 48);
  const auto again = ip::write_echo(room, *got, packet.h.source, packet.h.destination);
  require(again.has_value());
  const auto outer = [&] {
    if constexpr (std::is_same_v<Parsed, ip::parsed>)
      return ip::parse(*again, ip::verify::yes);
    else
      return ip::v6::parse(*again);
  }();
  require(outer.has_value());
  const auto back = ip::parse_echo(*outer, ip::verify::yes);
  require(back && back->request == got->request && back->id == got->id &&
          back->sequence == got->sequence && std::ranges::equal(back->data, got->data));
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  // On the heap, so that a write past the last place is seen.
  auto four = std::make_unique<ip::reassembler<2, 300>>();
  auto six = std::make_unique<ip::v6::reassembler<2, 300>>();
  time::instant now{};
  while (size >= 2) {
    const std::size_t length = std::min<std::size_t>(data[0], size - 2);
    now = now + time::seconds(data[1]);
    std::vector<std::byte> packet(length); // exactly its size
    if (length != 0)
      std::memcpy(packet.data(), data + 2, length);
    data += 2 + length;
    size -= 2 + length;
    if (const auto outer = ip::parse(packet, ip::verify::no)) {
      if (const auto whole = four->add(*outer, now)) {
        require(!whole->h.is_fragment());
        look(*whole);
      }
    } else if (const auto outer6 = ip::v6::parse(packet)) {
      if (const auto whole = six->add(*outer6, now))
        look(*whole);
    }
  }
  return 0;
}
