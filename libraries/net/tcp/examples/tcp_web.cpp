// A web server that brings its own TCP. Linux hands it whole packets, through a TUN device.
#include "page_server.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <unistd.h>

instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int failed(const char* what) {
  std::perror(what);
  return 1;
}

int main() {
  // A wire: one end is the network interface tun0 of Linux, the other is this file.
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI; // whole IP packets, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0)
    return failed("tun0");

  vtr::random::key secret{0, 0};
  if (getrandom(&secret, sizeof secret, 0) != sizeof secret)
    return failed("random numbers");

  const auto address = vtr::io::ipv4_address::from_octets(192, 0, 2, 2);
  page_server server({.address = address, .prefix_length = 24}, 80,
                     "HTTP/1.0 200 OK\r\n\r\nHello from a TCP of our own.\n", secret);
  const auto send = [wire](const ip::written& packet) {
    if (packet && write(wire, packet->data(), packet->size()) < 0)
      std::perror("a packet is lost"); // the connection will send it again
  };
  std::puts("http://192.0.2.2/ is open");
  std::fflush(stdout);

  for (;;) {
    const auto wait = (server.next_deadline() - now()).count_ms() + 1;
    pollfd incoming{wire, POLLIN, 0};
    if (poll(&incoming, 1, static_cast<int>(std::clamp<long>(wait, 0, 60'000))) > 0) {
      std::array<std::byte, 1500> packet;
      const auto size = read(wire, packet.data(), packet.size());
      if (size < 0)
        return failed("tun0");
      server.on_packet(std::span(packet).first(static_cast<std::size_t>(size)), now(), send);
    }
    server.on_timer(now(), send);
  }
}
