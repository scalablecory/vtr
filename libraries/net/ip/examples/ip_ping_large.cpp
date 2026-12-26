// Answers pings of any size. The large ones come in pieces, and so do the answers.
#include <array>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <random>
#include <span>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/ip/echo.hpp>
#include <vtr/ip/pieces.hpp>
#include <vtr/ip/reassembler.hpp>

namespace ip = vtr::ip;

constexpr ip::interface_config net{.address = vtr::io::ipv4_address::from_octets(192, 0, 2, 2),
                                   .prefix_length = 24};

vtr::time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

// guide: answer
// Up to four packets at a time whose pieces have not all come, each of any size.
ip::reassembler<4, 65515> incoming;

// Writes the answer into `room` if `packet` is a ping of our address, or the piece that makes one
// whole. Empty: there is nothing to answer, or not yet.
std::span<std::byte> answer_ping(std::span<const std::byte> packet, std::span<std::byte> room) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != net.address || !net.can_answer(outer->h.source))
    return {};
  const auto whole = incoming.add(*outer, now());
  if (!whole)
    return {};
  const auto ping = ip::parse_echo(*whole, ip::verify::yes);
  if (!ping || !ping->request)
    return {};
  const auto answer = ip::write_echo(room, ip::reply_to(*ping), net.address, whole->h.source);
  return answer.value_or(std::span<std::byte>{}); // the room is as large as any packet
}
// guide: end

int main() {
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI;
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tun0");
    return 1;
  }
  std::puts("192.0.2.2 answers pings of any size");
  std::fflush(stdout);

  // guide: loop
  constexpr std::size_t mtu = 1500;                             // what tun0 takes at a time
  auto id = static_cast<std::uint16_t>(std::random_device{}()); // of the next packet that is cut

  static std::array<std::byte, 65535> room;
  for (ssize_t size; (size = read(wire, room.data(), room.size())) > 0;) {
    const auto packet = std::span(room).first(static_cast<std::size_t>(size));
    const auto answer = answer_ping(packet, room);
    for (const std::span<std::byte> piece : ip::pieces_of(answer, mtu, id))
      if (write(wire, piece.data(), piece.size()) < 0)
        std::perror("a piece is lost");
    if (answer.size() > mtu)
      ++id;
  }
  // guide: end
  std::perror("tun0");
  return 1;
}
