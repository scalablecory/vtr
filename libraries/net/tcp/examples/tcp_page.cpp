// A web server that is a whole computer: IPv4 packets in, IPv4 packets out, one visitor at
// a time.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/tcp/limited_connection.hpp>
#include <vtr/tcp/packet.hpp>

namespace ip = vtr::ip;
namespace tcp = vtr::tcp;
using vtr::io::ipv4_endpoint;
using vtr::time::instant;
using vtr::time::seconds;

// guide: server
class page_server {
public:
  // `secret` comes from the machine's random numbers: who guesses the first number of a
  // connection can write into it from anywhere. A `page` over 4096 bytes is refused.
  page_server(ip::interface_config net, std::uint16_t port, std::string_view page,
              const vtr::random::key& secret)
      : net_(net), me_(net.address, port), page_(page), secret_(secret) {}

  // Takes a packet from the network. `send` gets each packet that goes out, or why there is none.
  void on_packet(std::span<const std::byte> packet, instant now, auto&& send) {
    const auto outer = ip::parse(packet, ip::verify::yes);
    if (!outer || outer->h.destination != net_.address || !net_.can_answer(outer->h.source))
      return;
    const auto in = tcp::parse(*outer, ip::verify::yes);
    if (!in)
      return;
    if (in->to == me_ && in->from == who_ && !visitor_.finished()) {
      visitor_.on_segment(in->segment, now);
    } else if (in->to == me_ && visitor_.reusable() && in->segment.opens()) {
      who_ = in->from;
      ended_ = 0;
      visitor_.reset(received_, sending_, {}, &few_objections_);
      visitor_.open_passive(in->segment, secret_, me_, who_, now);
      visitor_.give_up_at(now + seconds(20)); // too slow, or gone: the next one, please
    } else if (const auto no = tcp::refusal(in->segment)) {
      send(tcp::write_packet(room_, *no, in->to, in->from));
    }
    on_timer(now, send);
  }

  // Call this when next_deadline() has come.
  void on_timer(instant now, auto&& send) {
    visitor_.on_timer(now);
    answer(now);
    while (const auto out = visitor_.next_output(now))
      send(tcp::write_packet(room_, visitor_, *out, me_, who_));
  }
  instant next_deadline() const { return visitor_.next_deadline(); }

private:
  // Reads up to the empty line that ends a request, and then answers, whatever it was.
  void answer(instant now) {
    constexpr std::string_view end = "\r\n\r\n";
    std::byte b[1];
    while (ended_ < end.size() && visitor_.read(b) == 1) {
      const char c = std::to_integer<char>(b[0]);
      ended_ = c == end[ended_] ? ended_ + 1 : c == '\r' ? 1 : 0;
      if (ended_ == end.size() && visitor_.write(std::as_bytes(std::span(page_))) < page_.size())
        return visitor_.abort(); // larger than sending_: no page is better than half of one
    }
    if (ended_ == end.size() || visitor_.eof())
      visitor_.close(now, seconds(5)); // what else the visitor says is read and forgotten
  }

  ip::interface_config net_;
  ipv4_endpoint me_, who_;
  std::string_view page_; // it has to fit into sending_
  vtr::random::key secret_;
  std::array<std::byte, 4096> received_, sending_;
  std::array<std::byte, 1500> room_;
  tcp::challenge_limiter few_objections_; // ten answers a second to forged resets
  tcp::limited_connection visitor_;
  std::size_t ended_ = 0; // how much of the empty line has come
};
// guide: end

constexpr ipv4_endpoint server{{0xc0a8'0114}, 80};

// The bench: a browser on the other end of a wire.
struct visit {
  page_server& page;
  ipv4_endpoint me;
  std::array<std::byte, 4096> received, sending;
  std::array<std::byte, 1500> room;
  tcp::connection browser;

  visit(page_server& p, std::uint16_t port, instant now) : page(p), me({0xc0a8'0107}, port) {
    browser.reset(received, sending, {});
    browser.open_active(vtr::random::key{1, 2}, me, server, now); // fixed: this is a simulation
  }

  // Passes packets on until both sides are quiet, and prints what the server says.
  void run(instant now) {
    const auto to_browser = [&](const ip::written& packet) {
      const auto outer =
          packet ? ip::parse(*packet, ip::verify::yes) : std::unexpected(packet.error());
      const auto in = outer ? tcp::parse(*outer, ip::verify::yes) : std::unexpected(outer.error());
      if (in)
        browser.on_segment(in->segment, now);
      else
        std::printf("a bad packet: %s\n", ip::describe(in.error()));
    };
    while (const auto out = browser.next_output(now))
      if (const auto packet = tcp::write_packet(room, browser, *out, me, server))
        page.on_packet(*packet, now, to_browser);
    char text[256];
    while (const std::size_t n = browser.read(std::as_writable_bytes(std::span(text))))
      std::printf("%.*s", static_cast<int>(n), text);
    if (browser.eof())
      browser.shutdown_write();
  }
};

int main() {
  page_server page({.address = server.address(), .prefix_length = 24}, server.port(),
                   "HTTP/1.0 200 OK\r\n\r\nThe door is closed.\n", {0x5eed, 0x5eed});
  instant now{};

  visit first(page, 40000, now);
  first.run(now);
  first.browser.write(std::as_bytes(std::span(std::string_view("GET / HTTP/1.0\r\n\r\n"))));
  for (int i = 0; i < 3; ++i)
    first.run(now);
  std::printf("the browser is %s\n", tcp::to_string(first.browser.current()));

  // One that connects and then says nothing holds the only place, for a while.
  now = now + seconds(1);
  visit silent(page, 40001, now);
  silent.run(now);
  std::printf("a silent visitor: %s\n", tcp::to_string(silent.browser.current()));
  visit third(page, 40002, now);
  third.run(now);
  const bool refused = third.browser.error() == vtr::io::error::connection_refused;
  std::printf("the next one: %s\n", refused ? "refused" : "?");
  while (page.next_deadline() != instant::max()) {
    now = std::max(now, page.next_deadline());
    page.on_timer(now, [](const ip::written&) {}); // the silent one hears nothing
  }
  std::printf("the place is free after %lld s\n",
              static_cast<long long>(now.since_epoch().count_ms() / 1000));
}
