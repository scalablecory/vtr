// A thermometer that answers whoever asks it: packets in, packets out, no socket.
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/udp/udp.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;

// guide: read
struct question {
  ipv4_address from;
  std::uint16_t port;
  std::span<const std::byte> text; // inside the packet
};

// Whether another machine can have this address. An answer to one that cannot goes to
// everybody, or to ourselves.
bool is_a_machine(ipv4_address from, const ip::interface_config& net) {
  const auto first = from.octet(0);
  if (first == 0 || first == 127 || first >= 224 || from == net.address)
    return false;
  return net.prefix_length >= 31 || from != net.subnet_broadcast();
}

// What a received packet asks of our `service`, or nothing if it is not for us.
std::optional<question> read_question(std::span<const std::byte> packet,
                                      const ip::interface_config& net, std::uint16_t service) {
  const auto outer = ip::parse(packet, true); // true: check the header's sum
  if (!outer || outer->h.protocol != ip::proto::udp || outer->h.destination != net.address)
    return {};
  const ipv4_address from = outer->h.source;
  if (outer->h.is_fragment() || !is_a_machine(from, net)) // a fragment: not a whole datagram
    return {};
  const auto inner = udp::parse(outer->payload, from, net.address, true); // its sum, too
  if (!inner || inner->h.destination_port != service || inner->h.source_port == 0)
    return {};
  if (inner->h.source_port == service) // the answer of another service like this one
    return {};
  return question{from, inner->h.source_port, inner->payload};
}
// guide: end

// guide: write
// Writes `text` as a datagram from `me` to who asked. Empty: `room` is too small, or the
// answer would be longer than the question.
std::span<std::byte> write_answer(std::span<std::byte> room, std::string_view text,
                                  const question& asked, ipv4_address me, std::uint16_t service) {
  const std::size_t size = ip::header_size + udp::header_size + text.size();
  if (size > room.size() || size > 1500 || text.size() > asked.text.size())
    return {};
  const auto datagram = room.first(size).subspan(ip::header_size);
  std::ranges::copy(std::as_bytes(std::span(text)), datagram.begin() + udp::header_size);
  udp::finish(datagram, service, asked.port, me, asked.from);
  ip::write(room, {.total_length = static_cast<std::uint16_t>(size),
                   .dont_fragment = true,
                   .protocol = ip::proto::udp,
                   .source = me,
                   .destination = asked.from});
  return room.first(size);
}
// guide: end

constexpr auto me = ipv4_address::from_octets(192, 168, 1, 20);
constexpr ip::interface_config net{.address = me, .prefix_length = 24};
constexpr auto phone = ipv4_address::from_octets(192, 168, 1, 7);
constexpr std::uint16_t service = 7007;

// The bench: a question as the phone sends it.
struct received {
  std::array<std::byte, 64> bytes{};
  std::size_t size;

  received(ipv4_address from, std::uint16_t port, std::string_view text,
           std::uint16_t from_port = 40001) {
    const question as_if_asked{me, port, std::as_bytes(std::span(text))};
    size = write_answer(bytes, text, as_if_asked, from, from_port).size();
  }
  std::span<const std::byte> packet() const { return std::span(bytes).first(size); }
};

void show(const char* what, std::span<const std::byte> packet) {
  std::array<std::byte, 64> room;
  std::span<const std::byte> answer;
  const auto asked = read_question(packet, net, service);
  if (asked)
    answer = write_answer(room, "21.5 C", *asked, me, service);
  if (answer.empty())
    std::printf("%-20s no answer\n", what);
  else
    std::printf("%-20s %zu bytes, to port %u\n", what, answer.size(), asked->port);
}

int main() {
  received good(phone, service, "how warm?");
  show("a question", good.packet());

  received other(phone, 7008, "how warm?");
  show("another port", other.packet());

  received damaged = good;
  damaged.bytes[30] ^= std::byte{1}; // one bit of the text
  show("a bit flipped", damaged.packet());

  damaged.bytes[26] = damaged.bytes[27] = std::byte{0}; // no checksum was sent
  show("the same, no sum", damaged.packet());

  show("cut off", good.packet().first(good.size - 1));

  received brief(phone, service, "?");
  show("a short one", brief.packet());

  received other_service(phone, service, "21.5 C", service);
  show("from port 7007", other_service.packet());

  received everyone(net.subnet_broadcast(), service, "how warm?");
  show("from 192.168.1.255", everyone.packet());
}
