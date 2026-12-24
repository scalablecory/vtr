// The name of a machine that has IPv6 addresses too, and what a laptop hears that asks for it.
#include <cstdio>
#include <vtr/dns/message.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

using house = vtr::net::testing::basic_sim_network<vtr::net::testing::with_ipv6>;

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  // guide: both
  auto socket = vtr::net::legacy::udp6_bind(machine, mdns::port); // takes IPv4 as well
  if (!socket || !machine.join_group(mdns::group) || !machine.join_group6(mdns::group6))
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  mdns::responder names(
      *socket, loop, buffers, &vtr::net::interface_address,
      {.addresses = &vtr::net::interface_ipv6_addresses, .on_link = &vtr::net::interface_on_link6},
      &machine, {.seed = secret, .hostname = "coffee", .on_link = &vtr::net::interface_on_link});
  co_await names.run(stop);
  // guide: end
}

// Asks for all addresses of coffee.local and prints the first answer.
vtr::task<void> ask(house& all, vtr::net::stack& laptop, io::cancel_source& stop) {
  co_await all.ex.sleep_for(vtr::time::seconds(10));
  auto socket = laptop.udp_bind(0);
  vtr::paged_buffer_pool<> buffers{2048};
  dns::name coffee;
  coffee.assign("coffee.local");
  vtr::lease question = buffers.try_acquire();
  dns::writer w(question.spare());
  w.write_header({.qdcount = 1});
  w.write_question(coffee, dns::type_any, dns::class_in);
  question.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await socket.send_to(std::move(question), {mdns::group, mdns::port});

  const auto got = co_await socket.receive_from(buffers.try_acquire());
  dns::reader r(got.buffer.bytes());
  dns::reader::question asked;
  dns::reader::record one;
  if (r.read_header() && r.read_question(asked))
    while (r.read_record(one)) {
      char text[48] = {};
      if (one.type == dns::type_a && one.rdata.size() == 4)
        io::format(io::ipv4_address{vtr::load_be32(one.rdata.data())}, text);
      if (one.type == dns::type_aaaa && one.rdata.size() == 16) {
        io::ipv6_address address;
        std::memcpy(address.bytes.data(), one.rdata.data(), 16);
        io::format(address, text);
      }
      if (text[0] != '\0')
        std::printf("coffee.local is %s\n", text);
    }
  stop.request_cancel();
}

vtr::task<void> both(house& all) {
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, machine_life(all.add_host(2).net, all.ex, vtr::random::key{1, 2}, stop.token()),
      ask(all, all.add_host(9).net, stop));
}

} // namespace

int main() {
  house all;
  return all.run(both(all)) ? 0 : 1;
}
