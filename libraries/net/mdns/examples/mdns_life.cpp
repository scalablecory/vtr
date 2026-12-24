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

// The rest: how it stops, when the address goes as well.

// Stands for your DHCP client: whoever stops it takes the address from the machine.
vtr::task<void> network(small_house& house, io::cancel_token stop) {
  (void)co_await house.loop.sleep_for(vtr::time::seconds(86'400), stop);
  house.machine.configure({});
}

vtr::task<void> all_at_once(small_house& house, name_tag&, io::cancel_source& stop_name,
                            io::cancel_source& stop_network) {
  co_await house.loop.sleep_for(vtr::time::seconds(60));
  stop_network.request_cancel();
  stop_name.request_cancel();
}

vtr::task<void> name_first(small_house& house, name_tag& tag, io::cancel_source& stop_name,
                           io::cancel_source& stop_network) {
  co_await house.loop.sleep_for(vtr::time::seconds(60));
  // guide: order
  stop_name.request_cancel();
  while (tag.running())
    co_await tag.wait_for_change({});
  stop_network.request_cancel(); // the address goes here, and not before
  // guide: end
}

vtr::task<void> goodbyes(small_house& house, vtr::net::stack& listener, io::cancel_token stop) {
  auto socket = listener.udp_bind(mdns::port);
  listener.join_group(mdns::group);
  vtr::paged_buffer_pool<> buffers{2048};
  int heard = 0;
  while (true) {
    const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
    if (!got.status)
      break;
    dns::reader r(got.buffer.bytes());
    const auto header = r.read_header();
    dns::reader::record first;
    if (header && header->is_response() && r.read_record(first) && first.ttl == 0)
      ++heard;
  }
  std::printf("%6.1f s: goodbyes heard: %d\n", house.seconds(), heard);
}

using way = vtr::task<void> (*)(small_house&, name_tag&, io::cancel_source&, io::cancel_source&);

vtr::task<void> end(small_house& house, way stopping) {
  vtr::net::stack& neighbor = house.net.add_host(4).net;
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", {});
  io::cancel_source stop_name, stop_network, listening;
  vtr::exec::executor::deadline timer(house.loop, listening,
                                      house.loop.now() + vtr::time::seconds(61));
  co_await vtr::exec::when_all(
      listening, network(house, stop_network.token()), tag.run(stop_name.token()),
      goodbyes(house, neighbor, listening.token()), stopping(house, tag, stop_name, stop_network));
}

bool stopped(const char* what, way stopping) {
  std::puts(what);
  small_house house;
  return house.run(end(house, stopping));
}

} // namespace

int main() {
  small_house house;
  bool ran = house.run(both(house));
  ran &= stopped("name and address go at once", all_at_once);
  ran &= stopped("the name goes first", name_first);
  return ran ? 0 : 1;
}
