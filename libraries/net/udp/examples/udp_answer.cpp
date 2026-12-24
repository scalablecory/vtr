// A thermometer that answers whoever asks it: packets in, packets out, no socket.
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/udp/packet.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv4_endpoint;

constexpr ip::interface_config net{.address = ipv4_address::from_octets(192, 168, 1, 20),
                                   .prefix_length = 24};
constexpr ipv4_endpoint service{net.address, 7007};

// guide: answer
// Writes the answer to `packet` into `room`, which may be the packet itself. Empty: it is not
// for our service, or not fit to be answered.
std::span<std::byte> answer(std::span<const std::byte> packet, std::span<std::byte> room) {
  constexpr std::string_view text = "21.5 C";
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer)
    return {};
  const auto asked = udp::parse(*outer, ip::verify::yes);
  if (!asked || asked->to != service || asked->from.port() == 0)
    return {};
  if (!net.can_answer(asked->from.address()) || asked->from.port() == service.port())
    return {}; // everybody, nobody, or the answer of another service like this one
  if (text.size() > asked->payload.size()) // a forged sender must not get more than was sent
    return {};
  const auto sent = udp::write_packet(room, asked->to, asked->from, text);
  return sent ? *sent : std::span<std::byte>{};
}
// guide: end

// The bench: a question as the phone sends it.
struct question {
  std::array<std::byte, 64> bytes{};
  std::size_t size = 0;

  question(ipv4_endpoint from, ipv4_endpoint to, std::string_view text) {
    if (const auto sent = udp::write_packet(bytes, from, to, text))
      size = sent->size();
  }
  std::span<const std::byte> packet() const { return std::span(bytes).first(size); }
};

void show(const char* what, std::span<const std::byte> packet) {
  std::array<std::byte, 64> room;
  const auto sent = answer(packet, room);
  const auto outer = ip::parse(sent, ip::verify::yes);
  const auto got = outer ? udp::parse(*outer, ip::verify::yes) : std::unexpected(outer.error());
  if (!got)
    std::printf("%-20s no answer\n", what);
  else
    std::printf("%-20s %zu bytes, to port %u\n", what, sent.size(), got->to.port());
}

int main() {
  constexpr ipv4_endpoint phone{ipv4_address::from_octets(192, 168, 1, 7), 40001};
  const question good(phone, service, "how warm?");
  show("a question", good.packet());
  show("another port", question(phone, {net.address, 7008}, "how warm?").packet());

  question damaged = good;
  damaged.bytes[30] ^= std::byte{1}; // one bit of the text
  show("a bit flipped", damaged.packet());
  damaged.bytes[26] = damaged.bytes[27] = std::byte{0}; // no checksum was sent
  show("the same, no sum", damaged.packet());

  show("cut off", good.packet().first(good.size - 1));
  show("a short one", question(phone, service, "?").packet());
  show("from port 7007", question({phone.address(), 7007}, service, "21.5 C").packet());
  show("from 192.168.1.255",
       question({net.subnet_broadcast(), 40001}, service, "how warm?").packet());
}
