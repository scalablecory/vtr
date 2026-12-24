// Makes a device answer over IPv6: who has this address, and are you there?
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>

namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;
using vtr::io::ipv6_address;

constexpr auto me = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20);
constexpr vtr::io::mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};

// guide: finish
// Finishes the packet in `room`, whose ICMPv6 message of `size` bytes is in place.
std::span<std::byte> finish(std::span<std::byte> room, std::size_t size, ipv6_address from,
                            ipv6_address to) {
  icmp6::seal(from, to, room.subspan(v6::header_size, size)); // the checksum
  v6::write(room, {.payload_length = static_cast<std::uint16_t>(size),
                   .next_header = v6::next::icmp6,
                   .hop_limit = 255, // neighbours believe nothing that a router passed on
                   .source = from,
                   .destination = to});
  return room.first(v6::header_size + size);
}
// guide: end

// guide: answer
// Writes the answer to `packet` into `room` and returns it; empty if there is none, or if
// `room` is too small. As many bytes as the packet has are enough, but at least 72.
std::span<std::byte> answer(std::span<const std::byte> packet, std::span<std::byte> room) {
  const auto got = v6::parse(packet);
  if (!got || got->h.source.is_multicast() || got->h.source.is_loopback() || got->h.source == me)
    return {};
  const auto inside = v6::walk(*got, nullptr); // past the extension headers
  if (!inside || inside->protocol != v6::next::icmp6 || inside->upper.empty() ||
      room.size() < v6::header_size + 32) // 32: the answer to the first question
    return {};
  const ipv6_address from = got->h.source;
  const auto message = inside->upper;
  const auto out = room.subspan(v6::header_size);

  // "Who has this address?" goes to a group that our address belongs to.
  if (message[0] == std::byte{icmp6::type::neighbor_solicitation}) {
    const auto asked = icmp6::nd::parse_ns(got->h, message);
    if (!asked || asked->target != me || inside->fragment) // nobody sends this in pieces
      return {};
    const bool nobody = from.is_any(); // asked by one who wants to take the address
    const auto size = icmp6::nd::write_na(out, me, !nobody, true, my_mac);
    return finish(room, size, me, nobody ? ipv6_address::all_nodes() : from);
  }

  if (got->h.destination != me || from.is_any() || message.size() < icmp6::header_size ||
      message.size() > out.size() || icmp6::verify(from, me, message) != 0 ||
      message[0] != std::byte{icmp6::type::echo_request})
    return {};
  std::ranges::copy(message, out.begin());
  out[0] = std::byte{icmp6::type::echo_reply};
  out[2] = out[3] = std::byte{0};
  return finish(room, message.size(), me, from);
}
// guide: end

constexpr auto phone = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7);

void show(const char* what, std::span<const std::byte> packet) {
  std::array<std::byte, v6::minimum_mtu> room;
  const auto out = answer(packet, room);
  const auto sent = v6::parse(out);
  if (!sent) {
    std::printf("%s: no answer\n", what);
    return;
  }
  char to[46]{};
  vtr::io::format(sent->h.destination, to);
  std::printf("%s: type %d to %s\n", what, std::to_integer<int>(sent->payload[0]), to);
}

int main() {
  // The bench: what a phone sends.
  std::array<std::byte, v6::minimum_mtu> room{};
  const auto message = std::span(room).subspan(v6::header_size);
  const auto group = ipv6_address::solicited_node(me);
  auto size = icmp6::nd::write_ns(message, me, nullptr);
  show("who has it?", finish(room, size, phone, group));
  message[2] = message[3] = std::byte{0};
  show("may I have it?", finish(room, size, ipv6_address::any(), group));

  std::ranges::fill(room, std::byte{0});
  icmp6::write_echo(message, icmp6::type::echo_request, 1, 1);
  size = icmp6::header_size + 56;
  const auto ping = finish(room, size, phone, me);
  show("ping", ping);

  // The same ping behind an extension header: 8 bytes of padding, which mean nothing.
  std::vector<std::byte> longer(ping.begin(), ping.end());
  const std::array<std::byte, 8> options{
      std::byte{v6::next::icmp6}, {}, std::byte{1}, std::byte{4}};
  longer.insert(longer.begin() + v6::header_size, options.begin(), options.end());
  vtr::store_be16(longer.data() + 4, static_cast<std::uint16_t>(size + options.size()));
  longer[6] = std::byte{v6::next::destination};
  show("ping with options", longer);

  ping[60] ^= std::byte{1};
  show("a bit flipped", ping);
}
