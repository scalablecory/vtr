// Finds the routers on the way to a machine, as traceroute does.
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <vtr/ip/ipv4.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;

constexpr auto me = ipv4_address::from_octets(192, 168, 1, 20);
constexpr auto target = ipv4_address::from_octets(203, 0, 113, 9);
constexpr std::uint16_t my_id = 0x7a11; // tells our pings from another program's

using ping = std::array<std::byte, ip::header_size + ip::icmp::header_size>;

// guide: ping
// A ping that router number `hops` drops and reports, if there are so many on the way.
ping make_ping(ipv4_address to, std::uint8_t hops) {
  ping packet{};
  const auto message = std::span(packet).subspan(ip::header_size);
  message[0] = std::byte{ip::icmp::echo_request};
  vtr::store_be16(message.data() + 4, my_id);
  vtr::store_be16(message.data() + 6, hops); // its number, which comes back
  vtr::store_be16(message.data() + 2, ip::checksum(message));
  ip::write(packet, {.total_length = packet.size(),
                     .ttl = hops,
                     .protocol = ip::proto::icmp,
                     .source = me,
                     .destination = to});
  return packet;
}
// guide: end

// guide: read
struct finding {
  ipv4_address who;
  bool arrived;     // it is the target itself
  std::uint8_t why; // the ICMP type otherwise: 11 for a router on the way
};

// What a received packet says of our ping number `hops`; nothing if it is not about it.
std::optional<finding> read_answer(std::span<const std::byte> packet, ipv4_address to,
                                   std::uint8_t hops) {
  const auto got = ip::parse(packet, true);
  if (!got || got->h.destination != me || got->h.protocol != ip::proto::icmp ||
      got->h.is_fragment() || ip::checksum(got->payload) != 0)
    return {};
  const auto is_ours = [&](std::span<const std::byte> message) {
    return vtr::load_be16(message.data() + 4) == my_id &&
           vtr::load_be16(message.data() + 6) == hops;
  };

  // An error quotes our packet's beginning, and 8 bytes or more of what was in it.
  if (const auto error = ip::icmp::parse_error(got->payload, got->h.source)) {
    if (error->type != ip::icmp::time_exceeded && error->type != ip::icmp::dest_unreachable)
      return {}; // only advice: the ping went on
    if (error->original_source != me || error->original_destination != to ||
        error->protocol != ip::proto::icmp || !is_ours(error->transport))
      return {};
    return finding{error->reporter, false, error->type};
  }
  if (got->payload.size() >= ip::icmp::header_size && got->h.source == to &&
      got->payload[0] == std::byte{ip::icmp::echo_reply} && is_ours(got->payload))
    return finding{got->h.source, true, 0};
  return {};
}
// guide: end

// The bench: three routers, of which the second never says anything, then the target.
struct internet {
  std::array<std::byte, 64> answer{};

  // The answer to `packet`, empty if nothing comes back.
  std::span<const std::byte> carry(std::span<const std::byte> packet) {
    constexpr std::array<ipv4_address, 3> routers{{{0xc0a8'0101}, {0x0a14'0001}, {0xcb00'7101}}};
    const auto sent = ip::parse(packet, true);
    if (sent->h.ttl == 2)
      return {};
    const bool there = sent->h.ttl > routers.size();
    const auto message = std::span(answer).subspan(ip::header_size);
    answer = {};
    std::size_t size = ip::icmp::header_size;
    if (there) {
      std::ranges::copy(sent->payload, message.begin());
      message[0] = std::byte{ip::icmp::echo_reply};
    } else {
      message[0] = std::byte{ip::icmp::time_exceeded};
      std::ranges::copy(packet, message.begin() + ip::icmp::header_size);
      size += packet.size();
    }
    message[2] = message[3] = std::byte{0};
    vtr::store_be16(message.data() + 2, ip::checksum(message.first(size)));
    ip::write(answer, {.total_length = static_cast<std::uint16_t>(ip::header_size + size),
                       .protocol = ip::proto::icmp,
                       .source = there ? target : routers[sent->h.ttl - 1u],
                       .destination = me});
    return std::span(answer).first(ip::header_size + size);
  }
};

int main() {
  internet net;
  // guide: loop
  for (std::uint8_t hops = 1; hops <= 30; ++hops) {
    const auto answer = net.carry(make_ping(target, hops)); // empty: nothing came in time
    const auto found = read_answer(answer, target, hops);
    if (!found) {
      std::printf("%2d  no answer\n", hops);
      continue;
    }
    char who[16]{};
    vtr::io::format(found->who, who);
    std::printf("%2d  %s%s\n", hops, who, found->arrived ? ", arrived" : "");
    if (found->arrived || found->why != ip::icmp::time_exceeded)
      break; // there, or a router that knows no way
  }
  // guide: end
}
