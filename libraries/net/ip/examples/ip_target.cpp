// Answers a ping: a packet comes in, and its answer is written over it.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/ip/echo.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;

// guide: answer
// Writes the answer to a ping of our address over the ping. Empty: it is something else.
std::span<std::byte> answer_ping(std::span<std::byte> packet, const ip::interface_config& net) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != net.address || !net.can_answer(outer->h.source))
    return {};
  const auto ping = ip::parse_echo(*outer, ip::verify::yes);
  if (!ping || !ping->request)
    return {};
  const auto answer =
      ip::write_echo(packet, ip::reply_to(*ping), net.address, outer->h.source);
  return answer ? *answer : std::span<std::byte>{}; // it always fits: it is no longer than the ping
}
// guide: end

void show(const char* what, std::span<const std::byte> packet) {
  const auto got = ip::parse(packet, ip::verify::yes);
  const auto echo = got ? ip::parse_echo(*got, ip::verify::yes) : std::unexpected(got.error());
  if (!echo) {
    std::printf("%s: %s\n", what, ip::describe(echo.error()));
    return;
  }
  char from[16]{}, to[16]{};
  vtr::io::format(got->h.source, from);
  vtr::io::format(got->h.destination, to);
  std::printf("%s: %s > %s, %s %u, %zu bytes\n", what, from, to, echo->request ? "ping" : "answer",
              echo->sequence, echo->data.size());
}

int main() {
  constexpr ip::interface_config net{.address = ipv4_address::from_octets(192, 168, 1, 20),
                                     .prefix_length = 24};
  constexpr auto phone = ipv4_address::from_octets(192, 168, 1, 7);
  std::array<std::byte, 84> room;
  const std::array<std::byte, 56> data{};

  // The bench: what a phone sends, and what comes back.
  const auto try_it = [&](const char* what, ipv4_address from, const ip::echo& message) {
    const auto packet = ip::write_echo(room, message, from, net.address);
    if (!packet) {
      std::printf("%s: %s\n", what, ip::describe(packet.error()));
      return;
    }
    show(what, *packet);
    const auto answer = answer_ping(*packet, net);
    if (answer.empty())
      std::puts("  no answer");
    else
      show("  and back", answer);
  };
  try_it("a ping", phone, {.request = true, .id = 7, .sequence = 1, .data = data});
  try_it("an answer", phone, {.request = false, .id = 7, .sequence = 1, .data = data});
  try_it("from 192.168.1.255", net.subnet_broadcast(),
         {.request = true, .id = 7, .sequence = 1, .data = data});
}
