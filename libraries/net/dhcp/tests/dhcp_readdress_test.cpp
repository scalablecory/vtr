// dhcp_test: the client on an interface whose hardware address changes (set_mac), against a
// server that keeps its leases by client, as real ones do: the address of one client is not
// granted to another, and an INIT-REBOOT from a client without a lease gets silence (RFC 2131
// 4.3.2) or a NAK.
#include <vtr/net/testing/sim_network.hpp>

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <optional>
#include <vector>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
const io::mac_address other_mac{{0x02, 0, 0, 0, 0, 0x42}};
constexpr std::uint8_t first_host = 50; // the server's first address, then each next one

struct client_record {
  io::mac_address client;
  io::ipv4_address address;
};

// What the server does and what it saw.
struct lease_server {
  bool naks_unknown = false;     // an unknown client's INIT-REBOOT: a NAK, else silence
  unsigned ignored_messages = 0; // silence for the next N messages
  unsigned refused_requests = 0; // a NAK for the next N requests that answer an offer
  bool renews = true;
  std::vector<client_record> records;
  struct message_seen {
    dhcp::message message;
    std::vector<std::byte> raw;
  };
  std::vector<message_seen> seen;
  io::cancel_source stop;

  io::ipv4_address address_of(const io::mac_address& client) {
    for (const auto& record : records)
      if (record.client == client)
        return record.address;
    records.push_back({client, addr(static_cast<std::uint8_t>(first_host + records.size()))});
    return records.back().address;
  }
  [[nodiscard]] bool knows(const io::mac_address& client) const {
    return std::ranges::any_of(records, [&](const auto& r) { return r.client == client; });
  }
  [[nodiscard]] std::size_t count(dhcp::message_type type) const {
    return static_cast<std::size_t>(
        std::ranges::count_if(seen, [&](const auto& s) { return s.message.type == type; }));
  }

  // The answer to `m`, or none.
  std::optional<dhcp::message_type> judge(const dhcp::message& m) {
    if (ignored_messages > 0) {
      --ignored_messages;
      return std::nullopt;
    }
    if (m.type == dhcp::message_type::discover)
      return dhcp::message_type::offer;
    if (m.type != dhcp::message_type::request)
      return std::nullopt;
    if (!m.ciaddr.is_any())
      return renews ? std::optional(dhcp::message_type::ack) : std::nullopt;
    if (!m.server_id && !knows(m.chaddr)) // INIT-REBOOT
      return naks_unknown ? std::optional(dhcp::message_type::nak) : std::nullopt;
    if (m.server_id && refused_requests > 0) {
      --refused_requests;
      return dhcp::message_type::nak;
    }
    return m.requested == address_of(m.chaddr) ? dhcp::message_type::ack : dhcp::message_type::nak;
  }
};

std::uint32_t write_reply(std::span<std::byte> out, const dhcp::message& to,
                          dhcp::message_type type, io::ipv4_address address) {
  std::ranges::fill(out.first(300), std::byte{});
  out[0] = std::byte{2};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, to.xid);
  store_be32(out.data() + 16, address.value);
  std::memcpy(out.data() + 28, to.chaddr.bytes.data(), to.chaddr.bytes.size());
  store_be32(out.data() + 236, dhcp::magic_cookie);
  // The type, the server, a lease of 120 s, the mask.
  const std::uint8_t options[] = {53,  1,   static_cast<std::uint8_t>(type),
                                  54,  4,   10,
                                  0,   0,   1,
                                  51,  4,   0,
                                  0,   0,   120,
                                  1,   4,   255,
                                  255, 255, 0,
                                  255};
  std::memcpy(out.data() + 240, options, sizeof options);
  return 300;
}

task<void> serve(net::stack& st, lease_server& server) {
  auto socket = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  while (!server.stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), server.stop.token());
    if (!got.status)
      co_return;
    const auto raw = got.buffer.bytes();
    const auto message = dhcp::parse(raw);
    if (!message)
      continue;
    server.seen.push_back({*message, {raw.begin(), raw.end()}});
    const auto answer = server.judge(*message);
    if (!answer)
      continue;
    lease out = pool.try_acquire();
    const bool refused = *answer == dhcp::message_type::nak;
    out.commit(write_reply(out.spare(), *message, *answer,
                           refused ? io::ipv4_address{} : server.address_of(message->chaddr)));
    (void)co_await socket.send_to(std::move(out),
                                  {io::ipv4_address::broadcast(), dhcp::client_port});
  }
}

struct memory_store {
  std::optional<dhcp::stored_lease>* slot;
  std::optional<dhcp::stored_lease> load() noexcept { return *slot; }
  void save(const dhcp::stored_lease& lease) noexcept { *slot = lease; }
  void clear() noexcept { slot->reset(); }
};

// The server at 10.0.0.1, and a client, not yet running, on a host without an address.
struct readdress_world {
  using client_type =
      dhcp::client<net::legacy::udp_socket, exec::executor, net::dhcp_host_adapter, memory_store>;
  explicit readdress_world(std::uint64_t seed) : network(seed) {}
  readdress_world(const readdress_world&) = delete;
  readdress_world& operator=(const readdress_world&) = delete;
  ~readdress_world() {
    stop.request_cancel();
    run(seconds(10)); // a check of an address ends before run() does
    server.stop.request_cancel();
    run(milliseconds(10));
  }

  void start() {
    network.ex.spawn(serve(server_host.net, server));
    network.ex.spawn(client.run(stop.token()));
  }
  bool reach(dhcp::state wanted) {
    return network.run_until([&] { return client.current() == wanted; }, seconds(200));
  }
  void run(duration time) {
    (void)network.run_until([] { return false; }, time);
  }
  [[nodiscard]] io::ipv4_address address() const { return client_host.net.interface().address; }

  // The interface gets another hardware address. Then runs until the client is bound again:
  // true if it was, and had the first address at no time.
  bool readdress() {
    before = server.seen.size();
    client.set_mac(other_mac);
    bool kept = false;
    const bool bound = network.run_until(
        [&] {
          kept |= address() == addr(first_host) || slot.has_value();
          return client.current() == dhcp::state::bound || kept;
        },
        seconds(200));
    return bound && address() == addr(first_host + 1);
  }
  // Every message since names the new client, in chaddr and in option 61, and none the first
  // client's address.
  void check_identity() const {
    const std::byte option_61[] = {std::byte{61}, std::byte{7}, std::byte{1},
                                   std::byte{2},  std::byte{0}, std::byte{0},
                                   std::byte{0},  std::byte{0}, std::byte{0x42}};
    CHECK(server.seen.size() > before);
    for (std::size_t i = before; i < server.seen.size(); ++i) {
      CHECK(server.seen[i].message.chaddr == other_mac);
      CHECK(!std::ranges::search(server.seen[i].raw, option_61).empty());
      CHECK(server.seen[i].message.requested != addr(first_host));
    }
  }

  net::testing::sim_network network;
  net::testing::sim_host& server_host = network.add_host(1);
  net::testing::sim_host& client_host = network.add_host(2, false);
  lease_server server;
  std::optional<dhcp::stored_lease> slot;
  fixed_buffer_pool<2048, 8> pool;
  net::legacy::udp_socket socket = *net::legacy::udp_bind(client_host.net, dhcp::client_port);
  net::dhcp_host_adapter host{client_host.net};
  io::cancel_source stop;
  client_type client{socket,
                     network.ex,
                     host,
                     client_host.net.mac(),
                     pool,
                     {.seed = random::key{0x6468, 0x6370}},
                     memory_store{&slot}};
  std::size_t before = 0; // messages the server had seen at the change
};
} // namespace

TEST_CASE("dhcp: another hardware address is another client: its lease goes at once, and it "
          "starts from DISCOVER, whatever it was doing (RFC 2131 2, 4.3.2)") {
  for (const auto at :
       {dhcp::state::requesting, dhcp::state::probing, dhcp::state::bound, dhcp::state::renewing}) {
    readdress_world world(6);
    world.server.renews = false;
    world.start();
    REQUIRE(world.reach(at));
    if (at == dhcp::state::requesting) { // its request is on the way: let it get lost
      world.server.ignored_messages = 1;
      world.run(milliseconds(10));
      REQUIRE(world.client.current() == at);
    }
    CHECK(world.readdress());
    world.check_identity();
    CHECK_EQ(world.server.count(dhcp::message_type::discover), 2u);
  }
}

TEST_CASE("dhcp: after another hardware address neither a server silent about unknown clients "
          "nor one that sends them a NAK costs a wait") {
  for (const bool naks : {false, true}) {
    readdress_world world(7);
    world.server.naks_unknown = naks;
    world.start();
    REQUIRE(world.reach(dhcp::state::bound));
    const instant changed = world.network.w.now();
    CHECK(world.readdress());
    world.check_identity();
    CHECK_EQ(world.client.stats().reboots, 0u);
    // The first retransmission would come after 3 to 5 s; the address's probes take 4 to 7 s.
    CHECK_EQ(world.client.stats().discovers, 2u);
    CHECK(world.network.w.now() - changed < seconds(8));
  }
}

TEST_CASE("dhcp: after another hardware address a lost DISCOVER and a refused request are "
          "tried again") {
  readdress_world silent(8);
  silent.start();
  REQUIRE(silent.reach(dhcp::state::bound));
  silent.server.ignored_messages = 1;
  CHECK(silent.readdress());
  silent.check_identity();
  CHECK_EQ(silent.server.count(dhcp::message_type::discover), 3u);
  readdress_world refusing(9);
  refusing.start();
  REQUIRE(refusing.reach(dhcp::state::bound));
  refusing.server.refused_requests = 1;
  CHECK(refusing.readdress());
  refusing.check_identity();
  CHECK_EQ(refusing.client.stats().naks, 1u);
  CHECK_EQ(refusing.server.count(dhcp::message_type::discover), 3u);
}

TEST_CASE("dhcp: a hardware address set before the client runs is the one it asks with, and "
          "clears the stored lease") {
  readdress_world world(10);
  world.slot = dhcp::stored_lease{addr(40), addr(1)};
  world.client.set_mac(other_mac);
  CHECK(!world.slot.has_value());
  world.start();
  REQUIRE(world.reach(dhcp::state::bound));
  CHECK(world.server.knows(other_mac));
  CHECK_EQ(world.server.records.size(), 1u);
  CHECK_EQ(world.client.stats().reboots, 0u);
  CHECK_EQ(world.client.stats().discovers, 1u);
}
