// The web server of page_server.hpp without a network: its visitors and the time are
// simulated, so half a minute passes at once and every run is the same.
#include "page_server.hpp"
#include <algorithm>
#include <cstdio>

constexpr ipv4_endpoint server{{0xc000'0202}, 80}; // 192.0.2.2

// A browser on the other end of a wire.
struct visit {
  page_server& page;
  ipv4_endpoint me;
  vtr::paged_buffer_pool<> received{4096};
  std::array<std::byte, 4096> sending;
  std::array<std::byte, 1500> room;
  tcp::connection browser;

  visit(page_server& p, std::uint16_t port, instant now) : page(p), me({0xc000'0201}, port) {
    browser.reset(received, sending, {});
    browser.open_active(vtr::random::key{1, 2}, me, server, now); // fixed: this is a simulation
  }

  // Passes packets on until both sides are quiet, and prints what the server says.
  void run(instant now) {
    const auto to_browser = [&](const ip::written& packet) {
      const auto outer =
          packet ? ip::parse(*packet, ip::verify::yes) : std::unexpected(packet.error());
      const auto in = outer ? tcp::parse(*outer, ip::verify::yes) : std::unexpected(outer.error());
      if (!in)
        std::printf("a bad packet: %s\n", ip::describe(in.error()));
      else if (in->to == me)
        browser.on_segment(in->segment, now);
    };
    browser.on_timer(now);
    while (const auto out = browser.next_output(now))
      if (const auto packet = tcp::write_packet(room, browser, *out, me, server))
        page.on_packet(*packet, now, to_browser);
    char text[256];
    while (const std::size_t n = browser.read(std::as_writable_bytes(std::span(text))))
      std::printf("%.*s", static_cast<int>(n), text);
    if (browser.eof())
      browser.shutdown_write();
  }

  void ask() {
    browser.write(std::as_bytes(std::span(std::string_view("GET / HTTP/1.0\r\n\r\n"))));
  }
};

int main() {
  page_server page({.address = server.address(), .prefix_length = 24}, server.port(),
                   "HTTP/1.0 200 OK\r\n\r\nThe door is closed.\n", {0x5eed, 0x5eed});
  instant now{};
  const auto show = [&](const char* who, const visit& v) {
    std::printf("%2lld s  %s: %s\n", static_cast<long long>(now.since_epoch().count_ms() / 1000),
                who, tcp::to_string(v.browser.current()));
  };

  // One connects and then says nothing. The next one wants to see the page.
  visit silent(page, 40001, now);
  silent.run(now);
  show("the silent one", silent);
  visit next(page, 40002, now);
  next.run(now);
  show("the next one", next);

  while (next.browser.current() == tcp::state::syn_sent) {
    now = std::max(now, std::min(page.next_deadline(), next.browser.next_deadline()));
    page.on_timer(now, [](const ip::written&) {}); // the silent one hears nothing
    next.run(now);
  }
  show("the next one", next);
  next.ask();
  for (int i = 0; i < 3; ++i)
    next.run(now);
  show("the next one", next);
}
