// Answers a ping: a packet comes in, and goes back out changed into its answer.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/ip/ipv4.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;

// Writes the type and the checksum of an ICMP message whose other bytes are in place.
void finish_icmp(std::span<std::byte> message, std::uint8_t type) {
  message[0] = std::byte{type};
  message[2] = message[3] = std::byte{0};
  vtr::store_be16(message.data() + 2, ip::checksum(message));
}

// Turns a ping of `me` into the answer, in place. False: the packet is something else.
bool answer_ping(std::span<std::byte> packet, ipv4_address me) {
  const auto got = ip::parse(packet, true); // true: check the header's sum
  if (!got || got->h.destination != me || got->h.protocol != ip::proto::icmp)
    return false;
  if (got->h.is_fragment() || !got->options.empty())
    return false;
  const ipv4_address from = got->h.source;
  if (from == me || from.is_any() || from.is_broadcast() || from.is_multicast())
    return false; // an address that nobody can send from

  const auto message = packet.subspan(got->h.header_length, got->payload.size());
  if (message.size() < ip::icmp::header_size || ip::checksum(message) != 0 ||
      message[0] != std::byte{ip::icmp::echo_request})
    return false;
  finish_icmp(message, ip::icmp::echo_reply);

  ip::header back = got->h;
  back.source = me;
  back.destination = from;
  back.ttl = 64;
  ip::write(packet, back);
  return true;
}

void show(std::span<const std::byte> packet) {
  const auto got = ip::parse(packet, true);
  char from[16]{}, to[16]{};
  vtr::io::format(got->h.source, from);
  vtr::io::format(got->h.destination, to);
  std::printf("%s > %s: type %d, %zu bytes, ttl %d\n", from, to,
              std::to_integer<int>(got->payload[0]), got->payload.size(), got->h.ttl);
}

int main() {
  constexpr auto me = ipv4_address::from_octets(192, 168, 1, 20);
  // The bench: a ping of 56 bytes, as a phone sends it.
  std::array<std::byte, 84> packet{};
  const auto message = std::span(packet).subspan(ip::header_size);
  finish_icmp(message, ip::icmp::echo_request);
  ip::write(packet, {.total_length = packet.size(),
                     .protocol = ip::proto::icmp,
                     .source = ipv4_address::from_octets(192, 168, 1, 7),
                     .destination = me});

  show(packet);
  if (!answer_ping(packet, me))
    return 1;
  show(packet);
  std::printf("the answer again: %s\n", answer_ping(packet, me) ? "answered" : "left alone");
}
