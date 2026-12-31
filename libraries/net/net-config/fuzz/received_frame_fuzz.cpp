// What the first core of a machine reads of a stranger's frame to say whose it is
// (vtr/net_config/detail/received_frame.hpp, and `steer`). Byte 0 chooses a frame: a first and a
// later part of a UDP datagram over IPv4 and IPv6, one behind an extension header, ARP; or none,
// and the rest is the frame. Then three bytes for each change: where, and what; a place behind the
// end cuts the frame.
//
// Nothing outside the frame may be read. A part of a datagram must be one to `steer` too, for one
// core, with the same addresses and number in each of its parts.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/net_config/detail/received_frame.hpp>

using namespace vtr;

namespace {
using bytes = std::vector<std::byte>;

void require(bool ok) {
  if (!ok)
    std::abort();
}

void put(bytes& to, std::initializer_list<int> these) {
  for (const int one : these)
    to.push_back(std::byte(static_cast<std::uint8_t>(one)));
}
bytes start(int high, int low) {
  bytes it;
  put(it, {2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, high, low});
  return it;
}
bytes part4(bool first) {
  bytes it = start(8, 0);
  put(it, {0x45, 0, 0, 36, 0, 7, first ? 0x20 : 0, first ? 0 : 2, 64, 17, 0, 0});
  put(it, {10, 0, 0, 1, 10, 0, 0, 50, 0x20, 0, 0x13, 0x88, 0, 40, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8});
  return it;
}
bytes part6(bool first, bool options) {
  bytes it = start(0x86, 0xdd);
  put(it, {0x60, 0, 0, 0, 0, options ? 32 : 24, options ? 60 : 44, 64});
  for (int i = 0; i < 32; ++i)
    put(it, {i});
  if (options)
    put(it, {44, 0, 1, 4, 0, 0, 0, 0});
  put(it, {17, 0, 0, first ? 1 : 16, 0, 0, 0, 9, 0x20, 0, 0x13, 0x88, 0, 40, 0, 0});
  put(it, {1, 2, 3, 4, 5, 6, 7, 8});
  return it;
}
bytes arp() {
  bytes it = start(8, 6);
  put(it, {0, 1, 8, 0, 6, 4, 0, 2, 2, 0, 0, 0, 0, 2, 10, 0, 0, 50, 2, 0, 0, 0, 0, 1, 10, 0, 0, 1});
  return it;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace net;
  if (size == 0 || size > 2000)
    return 0;
  const std::array<bytes, 7> known{
      part4(true),        part4(false), part6(true, false), part6(false, false), part6(true, true),
      part6(false, true), arp()};
  const auto rest = std::span(data, size).subspan(1);
  bytes frame;
  if (const std::size_t which = data[0] % (known.size() + 1); which < known.size()) {
    frame = known[which];
    for (std::size_t i = 0; i + 3 <= rest.size(); i += 3) {
      const std::size_t at = static_cast<std::size_t>(rest[i] << 8 | rest[i + 1]);
      if (at < frame.size())
        frame[at] = std::byte{rest[i + 2]};
      else
        frame.resize(at % (frame.size() + 1));
    }
  } else {
    const auto raw = std::as_bytes(rest);
    frame.assign(raw.begin(), raw.end());
  }
  frame.shrink_to_fit(); // so a read past it is out of bounds for ASan

  (void)detail::is_for_all(frame);
  (void)detail::claims(frame, io::ipv4_address::from_octets(10, 0, 0, 50));
  const steer_result where = steer(flow_steering{.key = {1, 2}, .cores = 4}, frame);
  require(where.core < 4);
  const auto part = detail::part_of_datagram(frame);
  if (!part)
    return 0;
  require(where.to == steer_to::owner);
  detail::datagram_ways ways;
  const time::instant now{1'000'000'000};
  require(!ways.core_of(part->of, now));
  ways.goes_to(part->of, where.core, now);
  require(ways.core_of(part->of, now) == where.core);
  require(!ways.core_of(part->of, now + detail::datagram_joined_within));
  return 0;
}
