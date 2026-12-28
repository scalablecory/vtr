// For dhcp_test's cases: a scripted DHCP server with good or bad manners, and a world of that
// server and a client on a simulated network.
#pragma once

#include <vtr/net/testing/sim_network.hpp>

#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>

#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace vtr::dhcp::testing {
using namespace vtr::time;
using net::testing::addr;

inline constexpr io::ipv4_address mask_24 = io::ipv4_address::from_octets(255, 255, 255, 0);
inline constexpr unsigned always = 1'000'000;

struct refusing_server {
  unsigned naks = 0;    // how many REQUESTs it refuses, from now on
  unsigned refused = 0; // how many it has
  io::ipv4_address id = addr(1);
  io::ipv4_address offers = addr(50);
  std::optional<io::ipv4_address> acks = {}; // the ACK's address, if not the one asked for
  std::optional<io::ipv4_address> mask = mask_24;
  std::optional<io::ipv4_address> ack_mask = {}; // the ACK's mask, when it is another
  std::uint32_t lease_seconds = 120;
  bool away = false;                                  // it hears and does not answer
  bool grants_wishes = false;                         // offers what the DISCOVER asks for
  std::vector<instant> discovers = {}, requests = {}; // when each arrived
  std::vector<io::ipv4_address> wishes = {};          // each DISCOVER's option 50, or any()
  std::vector<io::ipv4_address> released = {}, declined = {};
  std::optional<io::ipv4_address> after_decline = {}; // what it offers from then on
  std::optional<io::ipv4_address> holds = {};         // acknowledged and not given back
  instant held_until = {};                            // and when that lease ends

  std::uint32_t write_reply(std::span<std::byte> out, const dhcp::message& to) {
    std::ranges::fill(out.first(300), std::byte{});
    const bool offer = to.type == dhcp::message_type::discover;
    dhcp::message_type type = offer ? dhcp::message_type::offer : dhcp::message_type::ack;
    if (!offer && naks > 0) {
      --naks;
      ++refused;
      type = dhcp::message_type::nak;
    }
    const io::ipv4_address asked = to.requested.value_or(to.ciaddr);
    const io::ipv4_address offered = grants_wishes && !asked.is_any() ? asked : offers;
    const io::ipv4_address given = offer ? offered : acks.value_or(asked);
    const auto mask_of_reply = offer || !ack_mask ? mask : ack_mask;
    if (type == dhcp::message_type::ack) {
      holds = given;
      held_until = requests.back() + seconds(lease_seconds);
    }
    out[0] = std::byte{2};
    out[1] = std::byte{1};
    out[2] = std::byte{6};
    store_be32(out.data() + 4, to.xid);
    store_be32(out.data() + 16, given.value);
    std::memcpy(out.data() + 28, to.chaddr.bytes.data(), to.chaddr.bytes.size());
    store_be32(out.data() + 236, dhcp::magic_cookie);
    std::byte* at = out.data() + 240;
    *at++ = std::byte{53};
    *at++ = std::byte{1};
    *at++ = static_cast<std::byte>(type);
    const auto number = [&at](std::uint8_t code, std::uint32_t value) {
      *at++ = std::byte{code};
      *at++ = std::byte{4};
      store_be32(at, value);
      at += 4;
    };
    number(54, id.value);
    number(51, lease_seconds);
    if (mask_of_reply)
      number(1, mask_of_reply->value);
    *at = std::byte{255};
    return 300;
  }
};

inline task<void> serve(net::stack& st, refusing_server& server, io::cancel_token stop) {
  auto socket = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      co_return;
    const auto message = dhcp::parse(got.buffer.bytes());
    if (!message || message->server_id.value_or(server.id) != server.id)
      continue; // or it is another server's
    if (message->type == dhcp::message_type::discover) {
      server.discovers.push_back(st.now());
      server.wishes.push_back(message->requested.value_or(io::ipv4_address::any()));
    } else if (message->type == dhcp::message_type::request) {
      server.requests.push_back(st.now());
    } else {
      if (message->type == dhcp::message_type::release)
        server.released.push_back(message->ciaddr);
      else if (message->type == dhcp::message_type::decline) {
        server.declined.push_back(message->requested.value_or(io::ipv4_address::any()));
        server.offers = server.after_decline.value_or(server.offers);
      }
      server.holds.reset();
      continue;
    }
    if (server.away)
      continue;
    lease out = pool.try_acquire();
    out.commit(server.write_reply(out.spare(), *message));
    (void)co_await socket.send_to(std::move(out),
                                  {io::ipv4_address::broadcast(), dhcp::client_port});
  }
}

struct slot_store {
  std::optional<dhcp::stored_lease>* slot;
  std::optional<dhcp::stored_lease> load() noexcept { return *slot; }
  void save(const dhcp::stored_lease& kept) noexcept { *slot = kept; }
  void clear() noexcept { slot->reset(); }
};

// The stack's socket, whose receives throw once `*broken` is set.
struct breaking_socket : net::legacy::udp_socket {
  bool* broken;
  auto receive_from(lease into, io::cancel_token until) {
    if (*broken)
      raise<io_failure>(errc::io_failure);
    return net::legacy::udp_socket::receive_from(std::move(into), until);
  }
};

// The stack's adapter, keeping what the client said it waits on (dhcp::wait_host): each
// wait with when it was told.
struct waits_host : net::dhcp_host_adapter {
  struct told {
    dhcp::wait wait;
    instant at;
  };
  // `stack` and `clock` must outlive this.
  waits_host(net::stack& stack, const exec::executor& clock) noexcept
      : dhcp_host_adapter(stack), clock_(&clock) {}
  void waiting(const dhcp::wait& w) noexcept { waits.push_back({w, clock_->now()}); }
  void waited() noexcept {}
  std::vector<told> waits; // in the order told

private:
  const exec::executor* clock_;
};

// The server at 10.0.0.1 and a running client on a host without an address, with `stored`
// as the lease it remembers. With `starts` false the client does not run yet.
struct refusal_world {
  using client_type = dhcp::client<breaking_socket, exec::executor, waits_host, slot_store,
                                   vtr::testing::counting_frames>;
  explicit refusal_world(refusing_server script = {}, std::optional<dhcp::stored_lease> stored = {},
                         duration initial_delay_max = {}, bool releases = true, bool starts = true)
      : server(std::move(script)), slot(stored), initial_delay(initial_delay_max),
        release_on_stop(releases), client_ended(!starts) {
    network.ex.spawn(serve(server_host.net, server, server_stop.token()));
    if (starts)
      network.ex.spawn(run_client(stop.token()));
  }
  task<void> run_client(io::cancel_token until) {
    try {
      // Through a pointer that Clang cannot see through, or it would elide the frame.
      task<void> (client_type::* volatile the_run)(io::cancel_token) = &client_type::run;
      co_await (client.*the_run)(until);
    } catch (const failure&) {
      client_threw = true;
    }
    client_ended = true;
  }
  refusal_world(const refusal_world&) = delete;
  refusal_world& operator=(const refusal_world&) = delete;
  ~refusal_world() {
    VTR_ASSERT(ends(seconds(10)));
    server_stop.request_cancel();
    run(milliseconds(10));
  }
  void run(duration time) {
    const instant until = network.w.now() + time;
    network.w.at(until, [] {}); // the clock goes there, whatever else is due
    (void)network.run_until([&] { return network.w.now() >= until; }, time);
  }
  // Stops the client; whether its run() then ends within `limit`.
  bool ends(duration limit) {
    stop.request_cancel();
    const bool ended = network.run_until([&] { return client_ended; }, limit);
    run(milliseconds(10)); // what it sent last arrives
    return ended;
  }
  bool reaches(dhcp::state wanted, duration limit) {
    return network.run_until([&] { return client.current() == wanted; }, limit);
  }
  bool discovers(std::size_t count, duration limit) {
    return network.run_until([&] { return server.discovers.size() >= count; }, limit);
  }
  bool refusals(unsigned count, duration limit) {
    return network.run_until([&] { return server.refused >= count; }, limit);
  }
  bool binds(duration limit) {
    return network.run_until([&] { return client.current() == dhcp::state::bound; }, limit);
  }
  // From the last REQUEST, which was refused, to the DISCOVER that has just come.
  [[nodiscard]] duration pause() const { return server.discovers.back() - server.requests.back(); }
  [[nodiscard]] io::ipv4_address address() const { return client_host.net.interface().address; }

  net::testing::sim_network network{9};
  net::testing::sim_host& server_host = network.add_host(1);
  net::testing::sim_host& client_host = network.add_host(2, false);
  refusing_server server;
  std::optional<dhcp::stored_lease> slot;
  duration initial_delay;
  bool release_on_stop;
  fixed_buffer_pool<2048, 8> pool;
  bool broken = false;
  breaking_socket socket{*net::legacy::udp_bind(client_host.net, dhcp::client_port), &broken};
  waits_host host{client_host.net, network.ex};
  io::cancel_source stop, server_stop;
  bool client_ended, client_threw = false;
  vtr::testing::counting_frames frames;
  client_type client{socket,
                     network.ex,
                     host,
                     client_host.net.mac(),
                     pool,
                     {.seed = random::key{0x6e61, 0x6b},
                      .initial_delay_max = initial_delay,
                      .release_on_stop = release_on_stop},
                     slot_store{&slot},
                     frames};
};

} // namespace vtr::dhcp::testing
