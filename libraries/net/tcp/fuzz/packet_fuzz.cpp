// Fuzzes tcp::parse on whole packets of both families. What it takes, and the refusal of it, must
// read back the same when they are written.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/tcp/packet.hpp>

namespace {
using namespace vtr;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

template <class Endpoint, class Read>
void look(const std::expected<tcp::received<Endpoint>, ip::error>& got, Read&& read) {
  if (!got)
    return;
  const tcp::segment& in = got->segment;
  std::vector<std::byte> room(40 + 60 + in.payload.size());
  const auto same = [&](const tcp::segment& out, const Endpoint& from, const Endpoint& to) {
    const auto packet = tcp::write_packet(room, out, from, to);
    require(packet.has_value());
    const auto back = read(*packet, ip::verify::yes);
    require(back && back->from == from && back->to == to &&
            back->segment.sequence == out.sequence &&
            back->segment.acknowledgment == out.acknowledgment &&
            back->segment.flags == out.flags && back->segment.window == out.window &&
            back->segment.ecn == out.ecn && std::ranges::equal(back->segment.payload, out.payload));
  };
  same(in, got->from, got->to);
  const auto no = tcp::refusal(in);
  require(no.has_value() == !in.has(tcp::flag::rst));
  if (no)
    same(*no, got->to, got->from);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::vector<std::byte> packet(size); // exactly its size
  if (size != 0)
    std::memcpy(packet.data(), data, size);
  const auto four = [](std::span<const std::byte> p, ip::verify sums) {
    return tcp::parse(*ip::parse(p, ip::verify::no), sums);
  };
  const auto six = [](std::span<const std::byte> p, ip::verify sums) {
    return tcp::parse(*ip::v6::parse(p), sums);
  };
  if (ip::parse(packet, ip::verify::no))
    look(four(packet, ip::verify::no), four);
  else if (ip::v6::parse(packet))
    look(six(packet, ip::verify::no), six);
  return 0;
}
