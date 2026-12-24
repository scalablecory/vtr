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

// Whether another machine can have this address. An answer to one that cannot goes to
// everybody, or to ourselves.
bool is_a_machine(ipv4_address from, const ip::interface_config& net) {
  const auto first = from.octet(0);
  if (first == 0 || first == 127 || first >= 224 || from == net.address)
    return false;
  return net.prefix_length >= 31 || from != net.subnet_broadcast();
}

// Turns a ping of our address into the answer, in place. False: it is something else.
bool answer_ping(std::span<std::byte> packet, const ip::interface_config& net) {
  const auto got = ip::parse(packet, true); // true: check the header's sum
  if (!got || got->h.destination != net.address || got->h.protocol != ip::proto::icmp)
    return false;
  if (got->h.is_fragment() || !got->options.empty() || !is_a_machine(got->h.source, net))
    return false;

  const auto message = packet.subspan(got->h.header_length, got->payload.size());
  if (message.size() < ip::icmp::header_size || ip::checksum(message) != 0 ||
      message[0] != std::byte{ip::icmp::echo_request})
    return false;
  finish_icmp(message, ip::icmp::echo_reply);

  ip::header back = got->h;
  back.source = got->h.destination;
  back.destination = got->h.source;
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
  constexpr ip::interface_config net{.address = ipv4_address::from_octets(192, 168, 1, 20),
                                     .prefix_length = 24};
  constexpr auto phone = ipv4_address::from_octets(192, 168, 1, 7);
  // The bench: a packet of 56 bytes behind the headers, as a phone's ping has them.
  const auto from = [&](ipv4_address source, std::uint8_t type) {
    std::array<std::byte, 84> packet{};
    finish_icmp(std::span(packet).subspan(ip::header_size), type);
    ip::write(packet, {.total_length = packet.size(),
                       .protocol = ip::proto::icmp,
                       .source = source,
                       .destination = net.address});
    return packet;
  };

  auto ping = from(phone, ip::icmp::echo_request);
  show(ping);
  if (!answer_ping(ping, net))
    return 1;
  show(ping);

  auto answer = from(phone, ip::icmp::echo_reply);
  std::printf("an answer: %s\n", answer_ping(answer, net) ? "answered" : "left alone");
  auto everyone = from(net.subnet_broadcast(), ip::icmp::echo_request);
  std::printf("a ping \"from\" 192.168.1.255: %s\n",
              answer_ping(everyone, net) ? "answered" : "left alone");
}
