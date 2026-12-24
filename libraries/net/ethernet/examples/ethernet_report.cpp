// Reports a line to a log server that has to be found first: UDP in IP in an Ethernet frame.
#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <vtr/ethernet/resolver.hpp>
#include <vtr/udp/packet.hpp>

namespace ethernet = vtr::ethernet;
namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv4_endpoint;
using vtr::io::ipv6_address;
using vtr::io::ipv6_endpoint;
using vtr::io::mac_address;
using vtr::time::instant;

constexpr mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr mac_address server_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}};
constexpr ip::interface_config net{.address = {0xc0a8'0114}, .prefix_length = 24};
constexpr ipv4_endpoint me{net.address, 40000}, server{{0xc0a8'0102}, 514};

// The device. This one only tells what it is given.
void transmit(const ip::written& frame) {
  if (frame)
    std::printf("a frame of %zu bytes\n", frame->size());
  else
    std::printf("no frame: %s\n", ip::describe(frame.error()));
}

// guide: report
class reporter {
public:
  // Sends `line`, unless the server is still being looked for or cannot be reached.
  ethernet::answer send(std::string_view line, instant now) {
    const auto way = who_.find(server.address(), now);
    if (way.answer == ethernet::answer::send)
      transmit(frame(way.mac, ethernet::type_ipv4, me, server, line));
    on_timer(now);
    return way.answer;
  }

  // The same to a group of IPv6, whose hardware address follows from its name.
  void send_to_all(std::string_view line) {
    constexpr ipv6_endpoint from{ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20), 40000};
    constexpr ipv6_endpoint all{ipv6_address::all_nodes(), 514};
    transmit(frame(mac_address::for_ipv6_multicast(all.address()), ethernet::type_ipv6, from, all,
                   line));
  }

  void on_arp(const ethernet::arp_packet& heard, instant now) {
    if (who_.learn(heard, now) == ethernet::heard::question)
      transmit(ethernet::write_arp_reply(room_, heard, my_mac));
  }
  instant next_deadline() const { return who_.next_deadline(); }
  void on_timer(instant now) {
    while (const auto out = who_.next_output(room_, now))
      if (!out->unanswered())
        transmit(out->question);
  }

private:
  // The packet is written where the frame has it, so nothing is copied twice.
  ip::written frame(const mac_address& to, std::uint16_t type, auto from, auto server,
                    std::string_view line) {
    return udp::write_packet(ethernet::payload_of(room_), from, server, line)
        .and_then([&](std::span<std::byte> packet) {
          return ethernet::write_frame(room_, {to, my_mac, type}, packet);
        });
  }

  ethernet::resolver<4> who_{my_mac, net};
  std::array<std::byte, 1514> room_;
};
// guide: end

int main() {
  reporter log;
  instant now{};
  constexpr std::string_view line = "<14>cellar: door open";
  if (log.send(line, now) == ethernet::answer::wait)
    std::puts("the server has to be found first");
  log.on_arp({ethernet::arp_op::reply, server_mac, server.address(), my_mac, net.address},
             now += vtr::time::milliseconds(2));
  log.send(line, now);
  log.send_to_all(line);
}
