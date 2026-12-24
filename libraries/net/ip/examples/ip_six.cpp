// Makes a device answer over IPv6: who has this address, and are you there?
#include <array>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/ip/echo.hpp>

namespace ip = vtr::ip;
namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;
using vtr::io::ipv6_address;

constexpr auto me = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20);
constexpr vtr::io::mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};

// guide: answer
// Writes the answer to `packet` into `room`, or says why there is none. It is empty if the
// question is not for us.
ip::written answer(std::span<const std::byte> packet, std::span<std::byte> room) {
  const auto outer = v6::parse(packet);
  if (!outer)
    return std::unexpected(outer.error());
  const ipv6_address from = outer->h.source;

  // "Who has this address?" goes to a group that our address belongs to. No extension header
  // stands before it, for neighbours do not send any.
  if (outer->h.next_header == v6::next::icmp6) {
    const auto asked = icmp6::nd::parse_ns(outer->h, outer->payload); // checks its sum, too
    if (asked && asked->target == me)
      return icmp6::nd::write_reply(room, *asked, from, my_mac);
  }

  const auto ping = ip::parse_echo(*outer, ip::verify::yes);
  if (!ping)
    return std::unexpected(ping.error());
  if (!ping->request || outer->h.destination != me || !v6::can_answer(from, me))
    return std::span<std::byte>{};
  return ip::write_echo(room, ip::reply_to(*ping), me, from);
}
// guide: end

void show(const char* what, std::span<const std::byte> packet) {
  std::array<std::byte, v6::minimum_mtu> room;
  const auto sent = answer(packet, room);
  const auto got = sent ? v6::parse(*sent) : std::unexpected(sent.error());
  if (!got) {
    std::printf("%s: %s\n", what, ip::describe(got.error()));
    return;
  }
  char to[46]{};
  vtr::io::format(got->h.destination, to);
  std::printf("%s: type %d to %s\n", what, std::to_integer<int>(got->payload[0]), to);
}

int main() {
  // The bench: what a phone sends.
  constexpr auto phone = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7);
  const auto group = ipv6_address::solicited_node(me);
  std::array<std::byte, v6::minimum_mtu> room;
  const auto ask = [&](const char* what, ipv6_address from) {
    std::array<std::byte, 32> message{};
    const auto size = icmp6::nd::write_ns(message, me, nullptr);
    icmp6::seal(from, group, std::span(message).first(size));
    if (const auto packet = ip::write_packet(room, v6::next::icmp6, std::span(message).first(size),
                                             from, group, {.ttl = 255}))
      show(what, *packet);
  };
  ask("who has it?", phone);
  ask("may I have it?", ipv6_address::any()); // by one who wants to take the address

  const std::array<std::byte, 56> data{};
  const auto ping = ip::write_echo(room, {.id = 1, .sequence = 1, .data = data}, phone, me);
  if (!ping)
    return 1;
  show("ping", *ping);

  // The same ping behind an extension header: 8 bytes of padding, which mean nothing.
  std::vector<std::byte> longer{
      std::byte{v6::next::icmp6}, {}, std::byte{1}, std::byte{4}, {}, {}, {}, {}};
  longer.insert(longer.end(), ping->begin() + v6::header_size, ping->end());
  std::array<std::byte, v6::minimum_mtu> other;
  if (const auto packet = ip::write_packet(other, v6::next::destination, longer, phone, me))
    show("ping with options", *packet);

  (*ping)[60] ^= std::byte{1};
  show("a bit flipped", *ping);
}
