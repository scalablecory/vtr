// A web server that is a whole computer: IPv4 packets in, IPv4 packets out, one visitor at
// a time.
#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <vtr/ip/ipv4.hpp>
#include <vtr/tcp/tcp.hpp>

namespace ip = vtr::ip;
namespace tcp = vtr::tcp;
using vtr::io::ipv4_address;
using vtr::time::instant;

struct address_and_port {
  ipv4_address address;
  std::uint16_t port;
  bool operator==(const address_and_port&) const = default;
};
using packet_room = std::array<std::byte, 1500>;

// guide: pack
// Makes the packet that carries `segment`, whose data is in place behind the headers.
std::span<const std::byte> pack(packet_room& room, tcp::segment segment, std::size_t data_size,
                                address_and_port from, address_and_port to) {
  const std::size_t head = tcp::header_length(segment);
  const std::size_t size = ip::header_size + head + data_size;
  segment.source_port = from.port;
  segment.destination_port = to.port;
  tcp::write(std::span(room).first(size).subspan(ip::header_size), segment, from.address,
             to.address);
  ip::write(room, {.tos = segment.ecn, // a mark by which routers say that they are full
                   .total_length = static_cast<std::uint16_t>(size),
                   .dont_fragment = true,
                   .protocol = ip::proto::tcp,
                   .source = from.address,
                   .destination = to.address});
  return std::span(room).first(size);
}

// The packet for what `connection` wants to send.
std::span<const std::byte> pack(packet_room& room, const tcp::connection& connection,
                                const tcp::outgoing& out, address_and_port from,
                                address_and_port to) {
  const std::size_t data_at = ip::header_size + tcp::header_length(out.seg);
  connection.copy_payload(out, std::span(room).subspan(data_at, out.payload_length));
  return pack(room, out.seg, out.payload_length, from, to);
}
// guide: end

// guide: server
class page_server {
public:
  // `random` gives numbers that nobody can guess: who guesses the first number of a
  // connection can write into it from anywhere. A `page` over 4096 bytes is refused.
  page_server(ip::interface_config net, std::uint16_t port, std::string_view page,
              std::uint32_t (*random)())
      : net_(net), me_{net.address, port}, page_(page), random_(random) {}

  // Takes a packet from the network. `send` gets each packet that goes out.
  void on_packet(std::span<const std::byte> packet, instant now, auto&& send) {
    const auto outer = ip::parse(packet, true);
    if (!outer || outer->h.destination != me_.address || outer->h.protocol != ip::proto::tcp ||
        outer->h.is_fragment() || !is_a_machine(outer->h.source))
      return;
    const ipv4_address from = outer->h.source;
    auto in = tcp::parse(outer->payload, from, me_.address, true);
    if (!in)
      return;
    in->ecn = outer->h.tos & 3;

    const address_and_port visitor{from, in->source_port};
    const bool to_us = in->destination_port == me_.port;
    const bool busy = !visitor_.finished() && visitor_.current() != tcp::state::time_wait;
    if (to_us && visitor == who_ && !visitor_.finished()) {
      visitor_.on_segment(*in, now);
    } else if (to_us && !busy && asks_to_connect(*in)) {
      who_ = visitor;
      request_end_ = 0;
      visitor_.reset(received_, sending_, {}, &few_objections_);
      visitor_.open_passive(*in, tcp::seq{random_()}, now, random_());
      give_up_ = now + vtr::time::seconds(20);
    } else if (!in->has(tcp::flag::rst)) {
      refuse(*in, visitor, send);
    }
    on_timer(now, send);
  }

  // Call this when next_deadline() has come.
  void on_timer(instant now, auto&& send) {
    visitor_.on_timer(now);
    answer();
    const bool served = visitor_.finished() || visitor_.current() == tcp::state::time_wait;
    if (!served && now >= give_up_)
      visitor_.abort(); // too slow, or gone: the next one, please
    if (served || now >= give_up_)
      give_up_ = instant::max();
    packet_room room;
    while (const auto out = visitor_.next_output(now))
      send(pack(room, visitor_, *out, me_, who_));
  }
  instant next_deadline() const { return std::min(visitor_.next_deadline(), give_up_); }

private:
  // Whether another machine can have this address.
  bool is_a_machine(ipv4_address from) const {
    const auto first = from.octet(0);
    return first != 0 && first != 127 && first < 224 && from != net_.address &&
           (net_.prefix_length >= 31 || from != net_.subnet_broadcast());
  }

  // The first segment of a connection. The two other marks say that it knows about `ecn`.
  static bool asks_to_connect(const tcp::segment& in) {
    return (in.flags & ~(tcp::flag::ece | tcp::flag::cwr)) == tcp::flag::syn;
  }

  // Reads up to the empty line that ends a request, and then answers, whatever it was.
  void answer() {
    std::byte b[1];
    while (visitor_.read(b) == 1) {
      if (visitor_.write_shut()) // answered: read what else comes, and forget it
        continue;
      constexpr std::string_view end = "\r\n\r\n";
      const char c = std::to_integer<char>(b[0]);
      request_end_ = c == end[request_end_] ? request_end_ + 1 : c == '\r' ? 1 : 0;
      if (request_end_ < end.size())
        continue;
      if (visitor_.write(std::as_bytes(std::span(page_))) < page_.size())
        return visitor_.abort(); // larger than sending_: no page is better than half of one
      visitor_.shutdown_write();
    }
    if (visitor_.eof())
      visitor_.shutdown_write(); // the visitor will ask for nothing more
  }

  // Tells the sender of a segment that belongs to nothing here to stop.
  void refuse(const tcp::segment& in, address_and_port to, auto&& send) {
    tcp::segment no;
    no.flags = tcp::flag::rst;
    if (in.has(tcp::flag::ack)) {
      no.sequence = in.acknowledgment;
    } else {
      no.flags |= tcp::flag::ack;
      no.acknowledgment = in.sequence + in.length();
    }
    packet_room room;
    send(pack(room, no, 0, {me_.address, in.destination_port}, to));
  }

  ip::interface_config net_;
  address_and_port me_;
  std::string_view page_; // it has to fit into sending_
  std::uint32_t (*random_)();
  std::array<std::byte, 4096> received_, sending_;
  tcp::challenge_limiter few_objections_; // ten answers a second to forged resets
  tcp::connection visitor_;
  address_and_port who_{};
  std::size_t request_end_ = 0; // how much of the empty line has come
  instant give_up_ = instant::max();
};
// guide: end
