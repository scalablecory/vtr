// Visits the web server of tcp_page.hpp, packet by packet.
#include "tcp_page.hpp"
#include <cstdio>
#include <string>
#include <vector>

constexpr address_and_port server{ipv4_address::from_octets(192, 168, 1, 20), 80};
constexpr ipv4_address browser = ipv4_address::from_octets(192, 168, 1, 7);

// The bench: a browser on the other end of a wire, which prints what passes.
struct visit {
  page_server& page;
  instant& now;
  address_and_port me;
  std::array<std::byte, 4096> received, sending;
  tcp::connection connection;
  std::string got;
  std::size_t packets = 0;

  visit(page_server& p, instant& clock, std::uint16_t port)
      : page(p), now(clock), me{browser, port} {
    connection.reset(received, sending, {});
    connection.open_active(tcp::seq{1000}, now, 0); // no secrets: this is a simulation
  }

  void on_packet(std::span<const std::byte> packet) {
    ++packets;
    const auto outer = ip::parse(packet, true);
    if (const auto in = tcp::parse(outer->payload, server.address, browser, true))
      connection.on_segment(*in, now);
  }

  // Passes packets on until both sides are quiet.
  void run() {
    const auto to_browser = [&](std::span<const std::byte> packet) { on_packet(packet); };
    packet_room room;
    while (const auto out = connection.next_output(now)) {
      ++packets;
      page.on_packet(pack(room, connection, *out, me, server), now, to_browser);
    }
    char text[256];
    while (const std::size_t n = connection.read(std::as_writable_bytes(std::span(text))))
      got.append(text, n);
    if (connection.eof())
      connection.shutdown_write();
  }
};

int main() {
  page_server page({.address = server.address, .prefix_length = 24}, server.port,
                   "HTTP/1.0 200 OK\r\n\r\nThe door is closed.\n", [] {
                     return 0x5eedu; // on a device: from its random number generator
                   });
  instant now{};
  const auto nobody = [](std::span<const std::byte>) {};

  visit first(page, now, 40000);
  first.run();
  first.connection.write(std::as_bytes(std::span(std::string_view("GET / HTTP/1.0\r\n\r\n"))));
  for (int i = 0; i < 3; ++i)
    first.run();
  std::printf("%s(%zu packets, the browser is %s)\n", first.got.c_str(), first.packets,
              tcp::to_string(first.connection.current()));

  // One that connects and then says nothing holds the only place, for a while.
  now = now + vtr::time::seconds(1);
  visit silent(page, now, 40001);
  silent.run();
  std::printf("a silent visitor: %s\n", tcp::to_string(silent.connection.current()));
  visit third(page, now, 40002);
  third.run();
  const bool refused = third.connection.error() == vtr::io::error::connection_refused;
  std::printf("the next one: %s\n", refused ? "refused" : "?");
  while (page.next_deadline() != instant::max()) {
    now = std::max(now, page.next_deadline());
    page.on_timer(now, nobody);
  }
  std::printf("the place is free after %lld s\n",
              static_cast<long long>(now.since_epoch().count_ms() / 1000));
}
