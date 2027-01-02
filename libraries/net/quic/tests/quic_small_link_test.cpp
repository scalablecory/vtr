// A client and a server that both look for larger datagrams, over the kernel's UDP sockets: on the
// loopback interface as it is, which takes them, and on one of 1,400 octets in a network of this
// test's own (unshare(2)), whose sockets refuse each probe.
#include <array>
#include <cstring>
#include <memory>
#include <net/if.h>
#include <netinet/in.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/larger_datagrams.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;
using namespace vtr::quic;

namespace {

using driver_t = driver<uring::udp_socket, exec::executor>;

// The loopback interface of a new network, 1,400 octets wide. False: none may be made here.
bool small_loopback() {
  if (::unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0)
    return false;
  const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  ::ifreq wanted{};
  std::memcpy(wanted.ifr_name, "lo", 3);
  wanted.ifr_mtu = 1400;
  bool ok = ::ioctl(fd, SIOCSIFMTU, &wanted) == 0;
  wanted.ifr_flags = IFF_UP | IFF_RUNNING;
  ok = ok && ::ioctl(fd, SIOCSIFFLAGS, &wanted) == 0;
  ::close(fd);
  return ok;
}

// One end: its connection with a search, and its handler, which sends `out` and takes `in`. The
// client opens the stream; the server sends back what it is sent.
struct side {
  explicit side(role which) : asks(which == role::client), tls({.side = which, .seed = 5}) {}

  connection_memory with_search() noexcept {
    connection_memory all = memory.memory();
    all.larger = &larger;
    return all;
  }

  void operator()(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
    if (!c.handshake_confirmed())
      return;
    if (asks && !opened)
      opened = c.open_stream(stream_kind::bidi).has_value();
    std::array<std::byte, 4096> buffer;
    bool fin = false;
    for (;;) {
      const auto got = c.read(0, buffer, fin);
      if (!got || *got == 0)
        break;
      in.insert(in.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*got));
      if (!asks)
        out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*got));
    }
    while (sent < out.size()) {
      const auto took = c.write(0, std::span(out).subspan(sent), io::flush);
      if (!took || *took == 0)
        break;
      sent += *took;
    }
    if (asks && in.size() == out.size())
      c.close(0);
  }

  bool asks, opened = false;
  std::vector<std::byte> out, in;
  std::size_t sent = 0;
  connection_storage<4, 16'384> memory;
  larger_datagrams larger;
  connection conn{with_search()};
  quic::testing::fake_tls tls;
  driver_stats stats;
};

struct ends {
  side client{role::client}, server{role::server};
  bool arrived = false;
};

task<void> stop_late(exec::executor& ex, io::cancel_token over, io::cancel_source& stop) {
  co_await io::pause_until(ex, ex.now() + time::seconds(20), over);
  stop.request_cancel();
}

task<void> ask(driver_t& d, side& client, io::cancel_source& over, io::cancel_token stop) {
  co_await d.run(client.conn, client, stop);
  over.request_cancel(); // which ends the server too
}

// 200,000 octets there and back.
void exchange(ends& both) {
  uring::ring ring;
  if (!ring.init())
    SKIP("no io_uring here");
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  paged_buffer_pool<> datagrams{2048};
  random::seeded_source entropy(1);
  const std::array<std::byte, 32> key{};
  const config cfg{.entropy = random::entropy_ref(entropy),
                   .static_key = key,
                   .max_udp_payload_size = 2048,
                   .max_streams_bidi = 2,
                   .max_streams_uni = 0};
  auto& [client, server, arrived] = both;
  client.out.resize(200'000);
  for (std::size_t i = 0; i < client.out.size(); ++i)
    client.out[i] = static_cast<std::byte>(i * 7 + i / 251);

  const io::ipv4_endpoint any{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
  auto client_socket = uring::udp_socket::bind(ring, any);
  auto server_socket = uring::udp_socket::bind(ring, any);
  REQUIRE(client_socket.never_fragment());
  REQUIRE(server_socket.never_fragment());
  connection* slots[] = {&server.conn};
  endpoint door(endpoint_config{.connection = cfg,
                                .tls = {&server.tls,
                                        +[](void* p, std::size_t) noexcept -> tls_session* {
                                          return static_cast<quic::testing::fake_tls*>(p);
                                        }}},
                slots);
  driver_t asking(client_socket, ex, datagrams, client.stats);
  driver_t serving(server_socket, ex, datagrams, server.stats);
  io::cancel_source over, stop;
  REQUIRE(client.conn.connect(cfg, client.tls, to_path(server_socket.local_endpoint()), ex.now()));
  REQUIRE(ex.spawn(serving.serve(door, server, stop.token())));
  REQUIRE(ex.spawn(stop_late(ex, over.token(), stop)));
  exec::run(ex, ask(asking, client, over, stop.token()), ring);
  exec::drain(ex, ring);
  arrived = client.in == client.out && server.in == client.out;
}

} // namespace

TEST_CASE("quic on a real socket: each side finds that the path takes larger datagrams") {
  auto both = std::make_unique<ends>();
  exchange(*both);
  CHECK(both->arrived);
  for (const side* one : {&both->client, &both->server}) {
    CHECK_EQ(one->larger.probes(), 1u);
    CHECK_EQ(one->larger.probes_lost(), 0u);
    CHECK_EQ(one->stats.socket_errors, 0u);
  }
}

// The last case: this process stays in the network that it makes.
TEST_CASE(
    "quic on a real socket: where the link takes 1,400 octets, each side's probes are refused "
    "and everything arrives in datagrams as before") {
  if (!small_loopback())
    SKIP("no network of this test's own may be made here");
  auto both = std::make_unique<ends>();
  exchange(*both);
  CHECK(both->arrived);
  for (const side* one : {&both->client, &both->server}) {
    CHECK(one->larger.probes() >= 1u);
    CHECK_EQ(one->larger.probes_lost(), one->larger.probes());
    CHECK_EQ(one->stats.socket_errors, one->larger.probes()); // and nothing else was refused
    CHECK_EQ(one->larger.falls(), 0u);
  }
}
