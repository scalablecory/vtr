// Fuzzes udp::parse on whole packets of both families. What it takes with its checksum, written
// again in the same room, must read back the same.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/udp/packet.hpp>

namespace {
using namespace vtr;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

template <class Read>
void look(std::vector<std::byte>& packet, Read&& read) {
  const auto got = read(ip::verify::no);
  const auto checked = read(ip::verify::yes);
  require(got.has_value() || !checked.has_value());
  if (!got)
    return;
  const std::vector<std::byte> data(got->payload.begin(), got->payload.end());
  const auto from = got->from, to = got->to;
  const auto again = udp::write_packet(packet, from, to, got->payload);
  require(again.has_value()); // it was in there, behind headers at least as long
  const auto back = read(ip::verify::yes);
  require(back && back->checked && back->from == from && back->to == to &&
          std::ranges::equal(back->payload, data));
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::vector<std::byte> packet(size); // exactly its size
  if (size != 0)
    std::memcpy(packet.data(), data, size);
  if (ip::parse(packet, ip::verify::no))
    look(packet,
         [&](ip::verify sums) { return udp::parse(*ip::parse(packet, ip::verify::no), sums); });
  else if (ip::v6::parse(packet))
    look(packet, [&](ip::verify sums) { return udp::parse(*ip::v6::parse(packet), sums); });
  return 0;
}
