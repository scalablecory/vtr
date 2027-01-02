// A web server that is a whole computer: IPv4 packets in, IPv4 packets out, one visitor at
// a time. tcp_web.cpp puts it on a real network, tcp_page.cpp on a simulated one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/limited_connection.hpp>
#include <vtr/tcp/packet.hpp>

namespace ip = vtr::ip;
namespace tcp = vtr::tcp;
using vtr::io::ipv4_endpoint;
using vtr::time::instant;
using vtr::time::seconds;

class page_server {
public:
  // `secret` comes from the machine's random numbers: who guesses the first number of a
  // connection can write into it from anywhere. `page` has to outlive
  // the server, and whoever asks for one over 4096 bytes is cut off.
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
    } else if (in->to == me_ && in->segment.opens()) {
      if (!visitor_.reusable())
        return; // the place is taken: no answer, and the visitor's TCP soon asks again
      who_ = in->from;
      ended_ = 0;
      visitor_.reset(received_, sending_, {.largest_window = 4096}, &few_objections_);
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
  vtr::paged_buffer_pool<> received_{4096}; // holds what came and is not read yet
  std::array<std::byte, 4096> sending_;
  std::array<std::byte, 1500> room_;
  tcp::challenge_limiter few_objections_; // ten answers a second to forged resets
  tcp::limited_connection visitor_;
  std::size_t ended_ = 0; // how much of the empty line has come
};
