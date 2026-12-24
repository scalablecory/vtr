// What a machine tells its network when it starts, gets another address, and stops; and for how
// long the others keep it.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <cstdio>
#include <vtr/dns/message.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

// Prints for how long others may keep what this message says. All computers in a house listen
// like this, and need not ask then.
void print(small_house& house, const vtr::lease& message) {
  dns::reader r(message.bytes());
  const auto header = r.read_header();
  if (!header || !header->is_response())
    return; // a question, or the machine asking whether its name is free
  std::printf("%6.1f s:", house.seconds());
  dns::reader::record one;
  for (unsigned i = 0; i < header->ancount && r.read_record(one); ++i) {
    if (one.type == dns::type_a && one.rdata.size() == 4) {
      char text[16] = {};
      io::format(io::ipv4_address{vtr::load_be32(one.rdata.data())}, text);
      std::printf(" coffee.local is %s, for %u s;", text, one.ttl);
    }
    if (one.type == dns::type_srv)
      std::printf(" where the service is, for %u s;", one.ttl);
    if (one.type == dns::type_ptr && i == 1)
      std::printf(" the service, for %u s;", one.ttl);
  }
  std::puts("");
}

vtr::task<void> listen(small_house& house, vtr::net::stack& listener, io::cancel_token stop) {
  auto socket = listener.udp_bind(mdns::port);
  listener.join_group(mdns::group);
  vtr::paged_buffer_pool<> buffers{2048};
  while (true) {
    const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
    if (!got.status)
      co_return;
    print(house, got.buffer);
  }
}

vtr::task<void> say_and_wait(small_house& house, const char* what, int seconds) {
  std::printf("%s\n", what);
  co_await house.loop.sleep_for(vtr::time::seconds(seconds));
}

vtr::task<void> life(small_house& house, name_tag& tag, io::cancel_source& stop,
                     io::cancel_source& listening) {
  co_await say_and_wait(house, "it starts", 60);
  // guide: moved
  house.machine.configure({io::ipv4_address::from_octets(10, 0, 0, 77), 24, {}});
  tag.address_changed();
  // guide: end
  co_await say_and_wait(house, "it has another address", 60);
  stop.request_cancel();
  co_await say_and_wait(house, "it stops", 1);
  listening.request_cancel();
}

vtr::task<void> both(small_house& house) {
  constexpr mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  vtr::net::stack& neighbor = house.net.add_host(4).net;
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  io::cancel_source stop, listening;
  co_await vtr::exec::when_all(listening, tag.run(stop.token()),
                               listen(house, neighbor, listening.token()),
                               life(house, tag, stop, listening));
}

} // namespace

int main() {
  small_house house;
  return house.run(both(house)) ? 0 : 1;
}
