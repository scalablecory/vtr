// Finds the routers on the way to a machine, as traceroute does.
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <vtr/ip/echo.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;

constexpr auto me = ipv4_address::from_octets(192, 168, 1, 20);
constexpr auto target = ipv4_address::from_octets(203, 0, 113, 9);
constexpr std::uint16_t my_id = 0x7a11; // tells our pings from another program's

// guide: ping
// A ping that router number `hops` drops and reports, if there are so many on the way.
ip::written write_ping(std::span<std::byte> room, ipv4_address to, std::uint8_t hops) {
  return ip::write_echo(room, {.id = my_id, .sequence = hops}, me, to, {.ttl = hops});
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
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != me)
    return {};
  if (const auto echo = ip::parse_echo(*outer, ip::verify::yes)) {
    if (!echo->request && outer->h.source == to && echo->id == my_id && echo->sequence == hops)
      return finding{to, true, 0};
    return {};
  }

  // An error quotes our packet's beginning, and 8 bytes or more of what was in it.
  const auto message = ip::carried_by(*outer, ip::proto::icmp);
  if (!message || ip::checksum(message->bytes) != 0)
    return {};
  const auto error = ip::icmp::parse_error(message->bytes, message->from);
  if (!error || (error->type != ip::icmp::time_exceeded && // the others are only advice
                 error->type != ip::icmp::dest_unreachable))
    return {};
  if (error->original_source != me || error->original_destination != to ||
      error->protocol != ip::proto::icmp || vtr::load_be16(error->transport.data() + 4) != my_id ||
      vtr::load_be16(error->transport.data() + 6) != hops)
    return {};
  return finding{error->reporter, false, error->type};
}
// guide: end

// The bench: three routers, of which the second never says anything, then the target.
struct internet {
  std::array<std::byte, 64> room{};

  // The answer to `packet`, empty if nothing comes back.
  std::span<const std::byte> carry(std::span<const std::byte> packet) {
    constexpr std::array<ipv4_address, 3> routers{{{0xc0a8'0101}, {0x0a14'0001}, {0xcb00'7101}}};
    const auto sent = ip::parse(packet, ip::verify::yes);
    const auto ping = sent ? ip::parse_echo(*sent, ip::verify::yes) : std::unexpected(sent.error());
    if (!ping || sent->h.ttl == 2)
      return {};
    if (sent->h.ttl > routers.size()) {
      const auto answer = ip::write_echo(room, ip::reply_to(*ping), target, me);
      return answer ? *answer : std::span<std::byte>{};
    }
    std::array<std::byte, 36> message{std::byte{ip::icmp::time_exceeded}};
    std::ranges::copy(packet, message.begin() + ip::icmp::header_size);
    ip::icmp::seal(message);
    const auto report =
        ip::write_packet(room, ip::proto::icmp, message, routers[sent->h.ttl - 1u], me);
    return report ? *report : std::span<std::byte>{};
  }
};

int main() {
  internet net;
  std::array<std::byte, 64> room;
  // guide: loop
  for (std::uint8_t hops = 1; hops <= 30; ++hops) {
    const auto ping = write_ping(room, target, hops);
    if (!ping)
      break;
    const auto answer = net.carry(*ping); // empty: nothing came in time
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
