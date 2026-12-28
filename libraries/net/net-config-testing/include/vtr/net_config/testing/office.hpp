// net::testing::office: a network that exists only in the program, for testing what a program
// does in good networks and bad ones (decision 0248):
//
//   net::testing::office office;
//   office.dhcp.now = net::testing::manner::silent;
//   office.loop.spawn(my_program(office.machine, office.loop, ..., stop.token()));
//   office.run_for(time::seconds(20));   // takes no time: the clock is a number
//   ... look at what the program did ...
//   office.finish(stop);                 // ends the program's tasks, or the test with a reason
//
// One cable with a machine that has no address yet, a DHCP server, a DHCPv6 server and a name
// server on 10.0.0.1, and a router's advertisements. Neighbors with names come with add_neighbor.
// While time goes by, a task that goes round without waiting is a panic that says so.
// Not for images.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/testing/neighbor.hpp>
#include <vtr/net_config/testing/pluggable_card.hpp>
#include <vtr/net_config/testing/servers.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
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
  stack& machine;      // the machine that the program runs on
  pluggable_card card; // its network card, with a cable that can be out
  exec::executor& loop = network.ex;

  // A test may change these at any time.
  dhcp_server dhcp;
  dhcp6_server dhcp6;
  // The name server, at the servers' addresses: 10.0.0.1, 2001:db8::53 (which the DHCPv6 server
  // tells of) and 2001:db8:0:1::53 (the router). It knows www.example.com, and what a test
  // writes into the other seven places of `hosts`; `mode` is its manner.
  dns::testing::server_script name_server{
      .hosts = {{{.name = "www.example.com",
                  .address = io::ipv4_address::from_octets(192, 0, 2, 10),
                  .address6 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 2, 0, 0, 0, 0x10)}}}};
  router router6 = router::none;
  // How many name servers the router tells of, from 2001:db8:0:1::53 on (3 at most), and for
  // how many seconds.
  std::uint8_t router_name_servers = 0;
  std::uint32_t name_server_seconds = 300;

  explicit office(std::uint64_t seed = 1) : office(seed, sim_limits(with_ipv6)) {}
  office(std::uint64_t seed, const stack_limits& limits)
      : network(seed, {}, limits), machine(network.add_host(2, false).net),
        card(network.hosts.back()->port) {
    // The machine speaks and hears through `card`, not as the network's other machines do.
    auto& host = *network.hosts.back();
    host.stop.request_cancel();
    attach_device(machine, card);
    loop.spawn(receive_loop(machine, card, host.rx, close_.token()));
    stack& servers = network.add_host(1).net;
    loop.spawn(dhcp.run(servers, close_.token()));
    loop.spawn(dhcp6.run(servers, close_.token()));
    (void)servers.add_ipv6_address(name_server_address(0, 0));
    (void)servers.add_ipv6_address(name_server_address(1, 0));
    loop.spawn(answer_names(servers, close_.token()));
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
    (void)run_until([this] { return loop.stats().live_tasks == 0; }, time::seconds(600));
  }

  // Lets `span` of the network's time go by.
  void run_for(time::duration span) {
    bool over = false;
    loop.spawn(wake_at(loop.now() + span, over));
    (void)run_until([&over] { return over; }, span + time::seconds(1));
  }
  // The end of a test: requests `stop` and lets time go by until every task that the test
  // spawned has ended. One that has not after an hour is a panic, since what it uses is about
  // to be destroyed.
  void finish(io::cancel_source& stop) {
    stop.request_cancel();
    if (!run_to_the_end())
      vtr::panic("office: a task of the test still runs, an hour after its stop was requested");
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
    return run_until(ended, time::seconds(3600));
  }

  // Gives the machine the address 10.0.0.2, for a test that is not about addresses.
  void give_addresses() { machine.configure({addr(2), 24, {}}); }
  // Pulls the network cable out of the machine, until plug_in: what it sends is lost, and so is
  // what the others send to it. The machine is not told, and keeps its address. Each may be
  // called twice.
  void unplug() noexcept { card.unplug(); }
  void plug_in() noexcept { card.plug_in(); }

  // A neighbor that is called `name` and offers `service`, or nothing: the first has the
  // address 10.0.0.10, and each other one the next that no machine has. The service's texts must
  // outlive the office. Throws: `invalid_argument` with an mdns::text_error for a name, type or
  // text that is not allowed, and `out_of_space` (`no_space`) after `max_neighbors` of them, or
  // when none of 10.0.0.10 to 10.0.0.49 is left. The office is as it was then.
  static constexpr std::size_t max_neighbors = 30;
  neighbor& add_neighbor(const char* name) { return add(name, nullptr); }
  neighbor& add_neighbor(const char* name, const mdns::service& service) {
    return add(name, &service);
  }
  // A bare machine with the address 10.0.0.`last`, for a test that has more to do with it than a
  // neighbor can. Throws: `state_conflict` (`address_in_use`) for a number that a machine of the
  // office has, or may come to have (1, 2, 9 and 153), `invalid_argument` for 0 and 255.
  stack& add_machine(std::uint8_t last) {
    if (last == 0 || last == 255)
      raise<invalid_argument>(errc::invalid_argument);
    if (last == laptop_number || last == router_mac.bytes[5] || taken(last))
      raise<state_conflict>(errc::address_in_use);
    return network.add_host(last).net;
  }
  // One more name server, at an address where none is: 10.0.0.`n` (mapped), which
  // `dhcp.name_server` tells of, or one of the others that the router (2001:db8:0:1::54 and ::55)
  // or the DHCPv6 server (2001:db8::54 and ::55) does. It says at first what `name_server` said
  // when it came, each answer `delay` after its question, and a test makes it say something else.
  // Throws: `state_conflict` (`address_in_use`) for an address where somebody is,
  // `invalid_argument` for one that is not in the office's networks, and `out_of_space`
  // (`no_space`) when it has no number left.
  struct own_name_server {
    dns::testing::server_script script;
    time::duration delay{};
  };
  own_name_server& add_name_server(const io::ipv6_address& at) {
    const bool four = at.is_v4_mapped();
    if (four ? (at.v4().value ^ addr(0).value) >> 8 != 0
             : !at.matches(name_server_address(0, 0), 64) &&
                   !at.matches(name_server_address(1, 0), 64))
      raise<invalid_argument>(errc::invalid_argument);
    if (at == name_server_address(0, 0) || at == name_server_address(1, 0) ||
        std::ranges::any_of(own_names_, [&](const names_there& n) { return n.at == at; }))
      raise<state_conflict>(errc::address_in_use);
    std::uint8_t last = 254;
    while (!four && (taken(last) || last == router_mac.bytes[5]))
      if (--last == 200)
        raise<out_of_space>(errc::no_space);
    stack& on = add_machine(four ? static_cast<std::uint8_t>(at.v4().value) : last);
    if (!four)
      (void)on.add_ipv6_address(at);
    names_there& made = own_names_.emplace_back(on, at);
    made.server.script = name_server;
    const std::size_t before = loop.stats().live_tasks;
    loop.spawn(answer_late(made, close_.token()));
    own_tasks_ += loop.stats().live_tasks - before;
    return made.server;
  }
  // Where a laptop on this network finds "coffee.local": nothing after three seconds. Throws:
  // `invalid_argument` for what is no name under .local.
  [[nodiscard]] std::optional<io::ipv4_address> laptop_finds(const char* name) {
    if (!laptop_)
      laptop_.emplace(network.add_host(laptop_number).net, loop,
                      machine_name_config{.seed = {9, 9}, .hostname = "laptop"});
    search it;
    loop.spawn(look_for(name, it));
    (void)run_until([&it] { return it.over; }, time::seconds(5));
    if (it.failure)
      std::rethrow_exception(it.failure);
    return it.found;
  }

  // The router speaks now, and not only once a minute.
  void advertise_now() {
    if (router6 != router::none || router_name_servers != 0)
      send_advertisement();
  }

private:
  static constexpr io::mac_address router_mac{{0x02, 0, 0, 0, 0, 0x99}};
  static constexpr std::uint8_t laptop_number = 9;

  // As the network's own, but a task that is ready again each time ends the test: the clock
  // stands still then. No honest program has this many turns at one moment.
  template <class Done>
  bool run_until(Done done, time::duration limit) {
    constexpr unsigned most_turns = 1'000'000;
    time::instant now = network.w.now();
    unsigned turns = 0;
    return network.run_until(
        [&] {
          if (done())
            return true;
          if (const time::instant then = std::exchange(now, network.w.now()); then != now)
            turns = 0;
          else if (++turns == most_turns)
            vtr::panic("office: a task goes round without waiting, so the clock stands still");
          return false;
        },
        limit);
  }

  // Whether a machine has the number, in its card's address or in its own.
  [[nodiscard]] bool taken(std::uint8_t last) const {
    for (const auto* host : network.hosts)
      if (host->port.mac().bytes[5] == last || host->net.interface().address == addr(last))
        return true;
    return false;
  }
  neighbor& add(const char* name, const mdns::service* service) {
    if (neighbors_.size() == max_neighbors)
      raise<out_of_space>(errc::no_space);
    if (next_ == nullptr) {
      std::uint8_t last = 10;
      while (taken(last))
        if (++last == 50) // the first that the DHCP server gives
          raise<out_of_space>(errc::no_space);
      next_ = &network.add_host(last);
    }
    const std::uint8_t last = next_->port.mac().bytes[5];
    next_->net.configure({addr(last), 24, {}});
    try {
      neighbors_.emplace_back(next_->net, loop, random::key{last, 1}, name, service);
    } catch (...) {
      next_->net.configure({}); // nobody is there until the next neighbor comes
      throw;
    }
    next_ = nullptr;
    return neighbors_.back();
  }

  // What laptop_finds waits for.
  struct search {
    std::optional<io::ipv4_address> found;
    std::exception_ptr failure;
    bool over = false;
  };
  task<void> look_for(const char* name, search& it) {
    try {
      const auto answer = co_await laptop_->find(name, time::seconds(3));
      if (answer)
        it.found = answer->v4();
    } catch (...) {
      it.failure = std::current_exception(); // for the caller of laptop_finds
    }
    it.over = true;
  }

  // For both families, over one socket.
  task<void> answer_names(stack& servers, io::cancel_token stop) {
    fixed_buffer_pool<2048, 4> buffers;
    auto socket = servers.udp6_bind(dns::server_port);
    co_await dns::testing::serve(socket, buffers, name_server, stop);
  }
  // A name server of its own, on a machine of its own.
  struct names_there {
    names_there(stack& on, const io::ipv6_address& where)
        : at(where), socket(on.udp6_bind(dns::server_port)) {}
    io::ipv6_address at;
    own_name_server server{};
    paged_buffer_pool<> buffers{2048};
    decltype(std::declval<stack&>().udp6_bind(dns::server_port)) socket;
  };
  // Each answer in a task of its own, so that no question waits for the delay of another.
  task<void> answer_late(names_there& it, io::cancel_token stop) {
    while (true) {
      auto got = co_await it.socket.receive_from(it.buffers.try_acquire(), stop);
      if (stop.requested())
        co_return;
      if (!got.status)
        continue; // a report on an answer that nobody waited for
      dns::testing::server_script& script = it.server.script;
      dns::reader r(got.buffer.bytes());
      const auto head = r.read_header();
      dns::reader::question asked;
      if (!head || head->is_response() || !r.read_question(asked))
        continue;
      ++script.queries;
      if (script.mode == dns::testing::server_script::reply::silent)
        continue;
      vtr::lease answer = it.buffers.try_acquire();
      const std::size_t size = dns::testing::build_reply(script, head->id, asked, answer.spare());
      if (size == 0)
        continue;
      answer.commit(static_cast<std::uint32_t>(size));
      loop.spawn(say(it, std::move(answer), got.status->source, it.server.delay, stop));
    }
  }
  task<void> say(names_there& it, vtr::lease answer, io::ipv6_endpoint to, time::duration delay,
                 io::cancel_token stop) {
    if (delay > time::duration{} && !co_await loop.sleep_for(delay, stop))
      co_return;
    const auto sent = co_await it.socket.send_to(std::move(answer), to, stop);
    it.server.script.replies += sent.status ? 1 : 0;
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
    std::byte space[16 + 2 * 32 + 8 + 3 * 16]{};
    std::size_t size = 16;
    space[0] = std::byte{icmp6::type::router_advertisement};
    // A network of 64 bits; with `own`, a machine makes itself an address in it.
    const auto tell_of = [&](std::uint16_t number, bool own) {
      std::byte* const option = space + size;
      option[0] = std::byte{icmp6::nd::option::prefix_information};
      option[1] = std::byte{4};
      option[2] = std::byte{64};
      option[3] = std::byte{own ? std::uint8_t{0xc0} : std::uint8_t{0x80}}; // on this link
      store_be32(option + 4, 86'400);
      store_be32(option + 8, 86'400);
      v6::write_address(option + 16,
                        io::ipv6_address::from_groups(0x2001, 0xdb8, 0, number, 0, 0, 0, 0));
      size += 32;
    };
    if (router6 == router::managed || router6 == router::both) {
      space[5] = std::byte{0x80};
      tell_of(0, false);
    }
    if (router6 == router::prefix || router6 == router::both)
      tell_of(1, true);
    if (router_name_servers != 0) {
      std::byte* const option = space + size;
      option[0] = std::byte{icmp6::nd::option::rdns_servers};
      option[1] = std::byte(static_cast<std::uint8_t>(1 + 2 * router_name_servers));
      store_be32(option + 4, name_server_seconds);
      for (std::uint8_t i = 0; i < router_name_servers; ++i)
        v6::write_address(option + 8 + 16 * i, name_server_address(1, i));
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
  // The `i`-th that is told of in a network; only the first of each is there, and what
  // add_name_server made.
  static constexpr io::ipv6_address name_server_address(std::uint16_t network_number,
                                                        std::uint8_t i) {
    return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, network_number, 0, 0, 0,
                                         static_cast<std::uint16_t>(0x53 + i));
  }

  fixed_buffer_pool<2048, 4> buffers_;
  sim::packet_port router_{network.seg, router_mac};
  io::cancel_source close_; // ends the office's own tasks
  std::size_t own_tasks_ = 0;
  std::deque<neighbor> neighbors_;    // each stays where it is
  std::deque<names_there> own_names_; // so do these
  // For the next neighbor, without an address: left by one that was refused, or null.
  basic_sim_host<with_ipv6>* next_ = nullptr;
  std::optional<machine_name<>> laptop_;
};

} // namespace vtr::net::testing
