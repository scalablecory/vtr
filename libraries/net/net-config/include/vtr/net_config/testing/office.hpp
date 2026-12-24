// net::testing::office: a network that exists only in the program, for testing what a program
// does in good networks and bad ones (decision 0244):
//
//   net::testing::office office;
//   office.dhcp.now = net::testing::manner::silent;
//   office.loop.spawn(my_program(office.machine, office.loop, ..., stop.token()));
//   office.run_for(time::seconds(20));   // takes no time: the clock is a number
//   ... look at what the program did ...
//   stop.request_cancel();
//   const bool ended = office.run_to_the_end();
//
// One cable with a machine that has no address yet, a DHCP server and a DHCPv6 server on 10.0.0.1,
// and a router's advertisements. Neighbors with names come with add_neighbor. It needs the
// `simulation` component, which the test links. Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/testing/neighbor.hpp>
#include <vtr/net_config/testing/servers.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// The network, its servers and its clock. The program's objects are made after it and go before.
class office {
public:
  // What the IPv6 router says, two seconds after the start and then once a minute.
  enum class router : std::uint8_t {
    none,    // nothing
    managed, // ask the DHCPv6 server for an address
    prefix,  // make one yourself, from 2001:db8:0:1::
    both,
  };

  basic_sim_network<with_ipv6> network;
  stack& machine; // the machine that the program runs on
  sim::packet_port& card;
  exec::executor& loop = network.ex;

  // A test may change these at any time.
  dhcp_server dhcp;
  dhcp6_server dhcp6;
  router router6 = router::none;
  // How many name servers the router tells of, from 2001:db8:0:1::53 on (3 at most), and for
  // how many seconds.
  std::uint8_t router_name_servers = 0;
  std::uint32_t name_server_seconds = 300;

  explicit office(std::uint64_t seed = 1) : office(seed, sim_limits(with_ipv6)) {}
  office(std::uint64_t seed, const stack_limits& limits)
      : network(seed, {}, limits), machine(network.add_host(2, false).net),
        card(network.hosts.back()->port) {
    stack& servers = network.add_host(1).net;
    loop.spawn(dhcp.run(servers, close_.token()));
    loop.spawn(dhcp6.run(servers, close_.token()));
    loop.spawn(advertise(close_.token()));
    own_tasks_ = loop.stats().live_tasks;
  }
  office(const office&) = delete;
  office& operator=(const office&) = delete;
  // The program's tasks have ended before (run_to_the_end).
  ~office() {
    for (neighbor& n : neighbors_)
      n.switch_off();
    close_.request_cancel();
    (void)network.run_until([this] { return loop.stats().live_tasks == 0; });
  }

  // Lets `span` of the network's time go by.
  void run_for(time::duration span) {
    bool over = false;
    loop.spawn(wake_at(loop.now() + span, over));
    (void)network.run_until([&over] { return over; }, span + time::seconds(1));
  }
  // Lets time go by until every task that the test spawned has ended: false when one has not
  // after an hour.
  [[nodiscard]] bool run_to_the_end() {
    const auto ended = [this] {
      std::size_t others = own_tasks_;
      for (const neighbor& n : neighbors_)
        others += n.running() ? 1 : 0;
      return loop.stats().live_tasks == others;
    };
    return network.run_until(ended, time::seconds(3600));
  }

  // Gives the machine the address 10.0.0.2, for a test that is not about addresses.
  void give_addresses() { machine.configure({addr(2), 24, {}}); }
  // A neighbor that is called `name` and offers `service`, or nothing: the first has the
  // address 10.0.0.10. Thirty of them at most. The service's texts must outlive the office.
  neighbor& add_neighbor(const char* name) { return add(name, nullptr); }
  neighbor& add_neighbor(const char* name, const mdns::service& service) {
    return add(name, &service);
  }
  // Where a laptop on this network finds "coffee.local": nothing after three seconds.
  [[nodiscard]] std::optional<io::ipv4_address> laptop_finds(const char* name) {
    if (!laptop_)
      laptop_.emplace(network.add_host(9).net, loop,
                      machine_name_config{.seed = {9, 9}, .hostname = "laptop"});
    std::optional<io::ipv4_address> found;
    bool over = false;
    loop.spawn(look_for(name, found, over));
    (void)network.run_until([&over] { return over; }, time::seconds(5));
    return found;
  }

  // The router speaks now, and not only once a minute.
  void advertise_now() {
    if (router6 != router::none || router_name_servers != 0)
      send_advertisement();
  }

private:
  static constexpr io::mac_address router_mac{{0x02, 0, 0, 0, 0, 0x99}};

  neighbor& add(const char* name, const mdns::service* service) {
    const auto last = static_cast<std::uint8_t>(10 + neighbors_.size());
    return neighbors_.emplace_back(network.add_host(last).net, loop, random::key{last, 1}, name,
                                   service);
  }
  task<void> look_for(const char* name, std::optional<io::ipv4_address>& found, bool& over) {
    const auto answer = co_await laptop_->find(name, time::seconds(3));
    if (answer)
      found = *answer;
    over = true;
  }

  task<void> wake_at(time::instant when, bool& over) {
    (void)co_await loop.sleep_until(when);
    over = true;
  }
  task<void> advertise(io::cancel_token stop) {
    time::duration pause = time::seconds(2); // the servers are ready then
    while (co_await loop.sleep_for(pause, stop)) {
      advertise_now();
      pause = time::seconds(60);
    }
  }
  // RFC 4861 4.2: 16 bytes, then options.
  void send_advertisement() {
    namespace icmp6 = ip::icmp6;
    namespace v6 = ip::v6;
    const auto from = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x99);
    const auto to = io::ipv6_address::all_nodes();
    std::byte space[16 + 32 + 8 + 3 * 16]{};
    std::size_t size = 16;
    space[0] = std::byte{icmp6::type::router_advertisement};
    if (router6 == router::managed || router6 == router::both)
      space[5] = std::byte{0x80};
    if (router6 == router::prefix || router6 == router::both) {
      std::byte* const option = space + size;
      option[0] = std::byte{icmp6::nd::option::prefix_information};
      option[1] = std::byte{4};
      option[2] = std::byte{64};   // bits
      option[3] = std::byte{0xc0}; // on this link, to make addresses from
      store_be32(option + 4, 86'400);
      store_be32(option + 8, 86'400);
      v6::write_address(option + 16, own_network(0));
      size += 32;
    }
    if (router_name_servers != 0) {
      std::byte* const option = space + size;
      option[0] = std::byte{icmp6::nd::option::rdns_servers};
      option[1] = std::byte(static_cast<std::uint8_t>(1 + 2 * router_name_servers));
      store_be32(option + 4, name_server_seconds);
      for (std::uint8_t i = 0; i < router_name_servers; ++i)
        v6::write_address(option + 8 + 16 * i, own_network(static_cast<std::uint16_t>(0x53 + i)));
      size += 8 + std::size_t{16} * router_name_servers;
    }
    const auto message = std::span(space).first(size);
    icmp6::seal(from, to, message);
    vtr::lease packet = buffers_.try_acquire();
    const auto frame = packet.append(
        static_cast<std::uint32_t>(ethernet::header_size + v6::header_size + message.size()));
    ethernet::write(frame,
                    {io::mac_address::for_ipv6_multicast(to), router_mac, ethernet::type_ipv6});
    v6::header header;
    header.payload_length = static_cast<std::uint16_t>(message.size());
    header.next_header = v6::next::icmp6;
    header.hop_limit = 255;
    header.source = from;
    header.destination = to;
    v6::write(frame.subspan(ethernet::header_size), header);
    std::memcpy(frame.data() + ethernet::header_size + v6::header_size, message.data(),
                message.size());
    (void)router_.try_transmit(std::move(packet));
  }
  static constexpr io::ipv6_address own_network(std::uint16_t last) {
    return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, last);
  }

  fixed_buffer_pool<2048, 4> buffers_;
  sim::packet_port router_{network.seg, router_mac};
  io::cancel_source close_; // ends the office's own tasks
  std::size_t own_tasks_ = 0;
  std::deque<neighbor> neighbors_; // each stays where it is
  std::optional<machine_name<>> laptop_;
};

} // namespace vtr::net::testing
