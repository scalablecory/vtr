// What strangers on the network can do to a machine's name: one that wants every name for
// itself, one that never stops asking, and one that sends noise.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <cstdio>
#include <vtr/dns/message.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

constexpr io::ipv4_endpoint everybody{mdns::group, mdns::port};

struct stranger {
  small_house& house;
  vtr::net::stack& stack;
  vtr::paged_buffer_pool<> buffers{2048};

  vtr::task<void> claim(vtr::net::udp_socket& socket, const dns::name& name) {
    vtr::lease message = buffers.try_acquire();
    dns::writer w(message.spare());
    const std::byte mine[4] = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{66}};
    w.write_header({.flags = dns::flag_qr | dns::flag_aa, .ancount = 1});
    w.write_record(name, dns::type_a, dns::class_in, 120, mine);
    message.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await socket.send_to(std::move(message), everybody);
  }

  // Says that it is coffee.local, and then the same of each name that a machine tries.
  vtr::task<void> wants_all(io::cancel_token stop) {
    auto socket = stack.udp_bind(mdns::port);
    stack.join_group(mdns::group);
    dns::name coffee;
    coffee.assign("coffee.local");
    co_await claim(socket, coffee);
    while (true) {
      const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      dns::reader r(got.buffer.bytes());
      const auto header = r.read_header();
      dns::reader::question tried;
      if (header && !header->is_response() && header->nscount != 0 && r.read_question(tried))
        co_await claim(socket, tried.qname);
    }
  }

  // Asks for coffee.local a thousand times a second, as a computer in this house would.
  vtr::task<void> asks_on(io::cancel_token stop) {
    auto socket = stack.udp_bind(mdns::port);
    dns::name coffee;
    coffee.assign("coffee.local");
    while (!stop.requested()) {
      vtr::lease question = buffers.try_acquire();
      dns::writer w(question.spare());
      w.write_header({.qdcount = 1});
      w.write_question(coffee, dns::type_a, dns::class_in);
      question.commit(static_cast<std::uint32_t>(w.size()));
      (void)co_await socket.send_to(std::move(question), everybody);
      (void)co_await house.loop.sleep_for(vtr::time::milliseconds(1), stop);
    }
  }

  // Sends 100 bytes of nothing in particular, a thousand times a second.
  vtr::task<void> makes_noise(io::cancel_token stop) {
    auto socket = stack.udp_bind(mdns::port);
    std::uint32_t noise = 1;
    while (!stop.requested()) {
      vtr::lease message = buffers.try_acquire();
      for (std::byte& b : message.append(100))
        b = static_cast<std::byte>((noise = noise * 1664525 + 1013904223) >> 24);
      (void)co_await socket.send_to(std::move(message), everybody);
      (void)co_await house.loop.sleep_for(vtr::time::milliseconds(1), stop);
    }
  }
};

void tell(small_house& house, const name_tag& tag) {
  const auto& s = tag.state().stats();
  const char* name = tag.name();
  std::printf("%6.0f s: name: %-9s sent %3llu, heard %llu\n", house.seconds(),
              name != nullptr ? name : "none",
              static_cast<unsigned long long>(s.probes + s.announcements + s.goodbyes +
                                              s.answered_multicast + s.answered_unicast +
                                              s.legacy_unicast),
              static_cast<unsigned long long>(s.received));
}

// The stranger comes after ten seconds, or before all, and leaves after 70.
vtr::task<void> watch(small_house& house, const name_tag& tag, io::cancel_source& come,
                      io::cancel_source& go, io::cancel_source& stop) {
  co_await house.loop.sleep_for(vtr::time::seconds(10));
  tell(house, tag);
  come.request_cancel();
  co_await house.loop.sleep_for(vtr::time::seconds(60));
  tell(house, tag);
  go.request_cancel();
  co_await house.loop.sleep_for(vtr::time::seconds(10));
  tell(house, tag);
  stop.request_cancel();
}

using habit = vtr::task<void> (stranger::*)(io::cancel_token);

vtr::task<void> visit(small_house& house, stranger& who, habit what, io::cancel_token come,
                      io::cancel_token go) {
  (void)co_await house.loop.sleep_for(vtr::time::seconds(3600), come);
  co_await (who.*what)(go);
}

vtr::task<void> evening(small_house& house, habit what, bool before_us) {
  constexpr mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  stranger who{house, house.net.add_host(66).net};
  io::cancel_source come, go, stop;
  if (before_us)
    come.request_cancel();
  co_await vtr::exec::when_all(stop, tag.run(stop.token()),
                               visit(house, who, what, come.token(), go.token()),
                               watch(house, tag, come, go, stop));
}

bool meet(const char* what, habit who, bool before_us = false) {
  std::puts(what);
  small_house house;
  return house.run(evening(house, who, before_us));
}

} // namespace

int main() {
  bool ran = meet("it wants every name, and is there before us", &stranger::wants_all, true);
  ran &= meet("it wants every name, and comes after 10 s", &stranger::wants_all);
  ran &= meet("it asks a thousand times a second", &stranger::asks_on);
  ran &= meet("it sends noise, a thousand times a second", &stranger::makes_noise);
  return ran ? 0 : 1;
}
