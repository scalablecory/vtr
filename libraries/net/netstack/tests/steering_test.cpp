// Flow steering for per-core stacks sharing one address (net/steering.hpp): the classifier
// on crafted frames, the stack's ephemeral share, and four stacks with one MAC and address
// behind a simulated multiqueue device that puts every frame on a random queue, so most
// frames reach a core that does not own them and steered_receive_loop must hand them on.
#include <vtr/net/testing/sim_network.hpp>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/testing/testing.hpp>

#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;
using namespace vtr::time;
using net::steer_to;
using net::testing::addr;

namespace {
using bytes = std::vector<std::byte>;

void put16(bytes& b, std::size_t at, std::uint16_t v) {
  b[at] = std::byte(v >> 8);
  b[at + 1] = std::byte(v & 0xff);
}

bytes eth_frame(std::uint16_t type, const bytes& payload) {
  bytes f(14, std::byte{0});
  f[0] = std::byte{0x02};
  f[6] = std::byte{0x02};
  f[11] = std::byte{1};
  put16(f, 12, type);
  f.insert(f.end(), payload.begin(), payload.end());
  return f;
}

constexpr std::uint8_t us4[4] = {10, 0, 0, 2};
constexpr std::uint8_t them4[4] = {10, 0, 0, 1};

bytes ports(std::uint16_t sport, std::uint16_t dport, std::size_t len = 20) {
  bytes b(len, std::byte{0});
  put16(b, 0, sport);
  put16(b, 2, dport);
  return b;
}

bytes ipv4(std::uint8_t proto, const std::uint8_t (&src)[4], const std::uint8_t (&dst)[4],
           const bytes& l4, std::uint16_t frag = 0) {
  bytes b(20, std::byte{0});
  b[0] = std::byte{0x45};
  put16(b, 2, static_cast<std::uint16_t>(20 + l4.size()));
  put16(b, 6, frag);
  b[8] = std::byte{64};
  b[9] = std::byte{proto};
  std::memcpy(b.data() + 12, src, 4);
  std::memcpy(b.data() + 16, dst, 4);
  std::uint32_t sum = 0; // a valid header checksum: a stack given the frame would take it
  for (std::size_t i = 0; i < 20; i += 2)
    sum += std::to_integer<std::uint32_t>(b[i]) << 8 | std::to_integer<std::uint32_t>(b[i + 1]);
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  put16(b, 10, static_cast<std::uint16_t>(~sum));
  b.insert(b.end(), l4.begin(), l4.end());
  return b;
}

bytes icmp(std::uint8_t type, const bytes& quoted) {
  bytes b(8, std::byte{0});
  b[0] = std::byte{type};
  b.insert(b.end(), quoted.begin(), quoted.end());
  return b;
}

std::array<std::uint8_t, 16> v6(std::uint8_t last) {
  std::array<std::uint8_t, 16> a{0xfd};
  a[15] = last;
  return a;
}

bytes ipv6(std::uint8_t nh, const std::array<std::uint8_t, 16>& src,
           const std::array<std::uint8_t, 16>& dst, const bytes& payload) {
  bytes b(40, std::byte{0});
  b[0] = std::byte{0x60};
  put16(b, 4, static_cast<std::uint16_t>(payload.size()));
  b[6] = std::byte{nh};
  b[7] = std::byte{64};
  std::memcpy(b.data() + 8, src.data(), 16);
  std::memcpy(b.data() + 24, dst.data(), 16);
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}

bytes extension(std::uint8_t next, const bytes& rest) { // 8 bytes of options
  bytes b(8, std::byte{0});
  b[0] = std::byte{next};
  b.insert(b.end(), rest.begin(), rest.end());
  return b;
}

bytes fragment6(std::uint8_t next, std::uint16_t offset_flags, const bytes& rest) {
  bytes b(8, std::byte{0});
  b[0] = std::byte{next};
  put16(b, 2, offset_flags);
  b.insert(b.end(), rest.begin(), rest.end());
  return b;
}

bytes arp(std::uint16_t op, const std::uint8_t (&sender)[4], const std::uint8_t (&target)[4]) {
  bytes b(28, std::byte{0});
  put16(b, 0, 1);
  put16(b, 2, 0x0800);
  b[4] = std::byte{6};
  b[5] = std::byte{4};
  put16(b, 6, op);
  std::memcpy(b.data() + 14, sender, 4);
  std::memcpy(b.data() + 24, target, 4);
  return b;
}

net::flow_steering four() {
  return {.key = random::key{0x0123456789abcdefull, 0xfedcba9876543210ull}, .cores = 4};
}

net::steer_result steer4(const bytes& frame) { return net::steer(four(), frame); }

std::uint16_t owner_of(std::uint16_t their_port, std::uint16_t our_port, std::uint8_t proto = 6) {
  const auto r = steer4(eth_frame(0x0800, ipv4(proto, them4, us4, ports(their_port, our_port))));
  VTR_ASSERT(r.to == steer_to::owner);
  return r.core;
}
} // namespace

TEST_CASE("steering: TCP and UDP to a service spread over the cores by a keyed hash") {
  unsigned per_core[4] = {};
  for (std::uint16_t p = 1000; p < 1256; ++p) {
    const auto o = owner_of(p, 80);
    REQUIRE(o < 4);
    ++per_core[o];
    CHECK_EQ(owner_of(p, 80), o); // stable
  }
  for (unsigned c : per_core)
    CHECK(c > 32u); // 256 flows, none starved
  // The key decides: another key moves flows.
  auto other = four();
  other.key = random::key{1, 2};
  unsigned moved = 0;
  for (std::uint16_t p = 1000; p < 1256; ++p)
    moved += net::steer(other, eth_frame(0x0800, ipv4(6, them4, us4, ports(p, 80)))).core !=
             owner_of(p, 80);
  CHECK(moved > 64u);
  // One core: everything is its own.
  net::flow_steering one = four();
  one.cores = 1;
  const auto r = net::steer(one, eth_frame(0x0800, ipv4(6, them4, us4, ports(1000, 80))));
  CHECK(r.to == steer_to::this_core);
}

TEST_CASE("steering: a local ephemeral port belongs to port % cores, for TCP and UDP") {
  for (std::uint16_t p :
       {std::uint16_t{49152}, std::uint16_t{50001}, std::uint16_t{50002}, std::uint16_t{65535}}) {
    CHECK_EQ(owner_of(80, p), static_cast<std::uint16_t>(p % 4));
    CHECK_EQ(owner_of(53, p, 17), static_cast<std::uint16_t>(p % 4));
  }
  // Just below the range: the hash, not the port.
  unsigned by_port = 0;
  for (std::uint16_t p = 49000; p < 49152; ++p)
    by_port += owner_of(80, p) == p % 4;
  CHECK(by_port < 120u);
}

TEST_CASE("steering: ICMP errors go to the owner of the datagram they quote") {
  // Our segment from port 80 to their 1234, quoted in an unreachable (and a time
  // exceeded, and a fragmentation needed): the owner of the flow 1234 -> 80.
  const bytes ours = ipv4(6, us4, them4, ports(80, 1234, 8));
  for (unsigned t : {3u, 4u, 5u, 11u, 12u}) {
    const auto type = static_cast<std::uint8_t>(t);
    const auto r = steer4(eth_frame(0x0800, ipv4(1, them4, us4, icmp(type, ours))));
    CHECK(r.to == steer_to::owner);
    CHECK_EQ(r.core, owner_of(1234, 80));
  }
  const auto e = steer4(
      eth_frame(0x0800, ipv4(1, them4, us4, icmp(3, ipv4(17, us4, them4, ports(50003, 53, 8))))));
  CHECK_EQ(e.core, 3);
  // Echo, and an error quoting too little: the core it reached.
  CHECK(steer4(eth_frame(0x0800, ipv4(1, them4, us4, icmp(8, ours)))).to == steer_to::this_core);
  CHECK(steer4(
            eth_frame(0x0800, ipv4(1, them4, us4, icmp(3, bytes(ours.begin(), ours.begin() + 22)))))
            .to == steer_to::this_core);
}

TEST_CASE("steering: IPv6 TCP and UDP, through extension headers, and ICMPv6 errors") {
  const auto them = v6(1), us = v6(2);
  const auto direct = steer4(eth_frame(0x86dd, ipv6(6, them, us, ports(4000, 443))));
  REQUIRE(direct.to == steer_to::owner);
  const auto through =
      steer4(eth_frame(0x86dd, ipv6(0, them, us, extension(60, extension(6, ports(4000, 443))))));
  CHECK(through.to == steer_to::owner);
  CHECK_EQ(through.core, direct.core);
  CHECK_EQ(steer4(eth_frame(0x86dd, ipv6(17, them, us, ports(53, 50001)))).core, 1);
  // An atomic fragment (RFC 6946) is not a fragment.
  const auto atomic =
      steer4(eth_frame(0x86dd, ipv6(44, them, us, fragment6(6, 0, ports(4000, 443)))));
  CHECK(atomic.to == steer_to::owner);
  CHECK_EQ(atomic.core, direct.core);
  // Packet too big quoting our segment 443 -> 4000.
  bytes quoted = ipv6(6, us, them, ports(443, 4000, 8));
  bytes ptb(8, std::byte{0});
  ptb[0] = std::byte{2};
  ptb.insert(ptb.end(), quoted.begin(), quoted.end());
  const auto e = steer4(eth_frame(0x86dd, ipv6(58, them, us, ptb)));
  CHECK(e.to == steer_to::owner);
  CHECK_EQ(e.core, direct.core);
}

// Review P9D-3: the stack walks any number of extension headers, so the classifier must
// too, or a segment behind many of them reaches a core that answers it with a reset.
TEST_CASE("steering: IPv6 TCP behind more extension headers than eight goes to its owner") {
  const auto them = v6(1), us = v6(2);
  const auto direct = steer4(eth_frame(0x86dd, ipv6(6, them, us, ports(4000, 49153))));
  REQUIRE(direct.to == steer_to::owner);
  CHECK_EQ(direct.core, 1);
  for (const unsigned n : {8u, 9u, 40u, 150u}) {
    bytes chain = ports(4000, 49153);
    for (unsigned i = 0; i < n; ++i)
      chain = extension(i == 0 ? 6 : 60, chain);
    const bytes ip = ipv6(60, them, us, chain);
    // The stack takes it as TCP...
    const auto pk = ip::v6::parse(ip);
    REQUIRE(pk.has_value());
    const auto c = ip::v6::walk(*pk, nullptr);
    REQUIRE(c.has_value());
    CHECK_EQ(c->protocol, 6);
    // ...and so does the classifier.
    const auto r = steer4(eth_frame(0x86dd, ip));
    CHECK(r.to == steer_to::owner);
    CHECK_EQ(r.core, direct.core);
  }
}

TEST_CASE("steering: address resolution reaches every core that may need it") {
  CHECK(steer4(eth_frame(0x0806, arp(1, them4, us4))).to == steer_to::this_core);    // request
  CHECK(steer4(eth_frame(0x0806, arp(2, them4, us4))).to == steer_to::every_core);   // reply
  CHECK(steer4(eth_frame(0x0806, arp(1, them4, them4))).to == steer_to::every_core); // gratuitous
  constexpr std::uint8_t zero[4] = {};
  CHECK(steer4(eth_frame(0x0806, arp(1, zero, us4))).to == steer_to::every_core); // probe
  const auto them = v6(1), us = v6(2);
  auto nd = [&](std::uint8_t type, const std::array<std::uint8_t, 16>& src) {
    bytes m(24, std::byte{0});
    m[0] = std::byte{type};
    return steer4(eth_frame(0x86dd, ipv6(58, src, us, m))).to;
  };
  CHECK(nd(135, them) == steer_to::this_core);  // NS
  CHECK(nd(135, {}) == steer_to::every_core);   // DAD
  CHECK(nd(136, them) == steer_to::every_core); // NA
  CHECK(nd(134, them) == steer_to::every_core); // RA
  CHECK(nd(137, them) == steer_to::every_core); // redirect
  CHECK(nd(128, them) == steer_to::this_core);  // echo
}

TEST_CASE("steering: fragments go by their addresses; fragmented TCP is dropped") {
  constexpr std::uint8_t other[4] = {10, 0, 0, 9};
  const auto first = steer4(eth_frame(0x0800, ipv4(17, them4, us4, ports(53, 80), 0x2000)));
  const auto later = steer4(eth_frame(0x0800, ipv4(17, them4, us4, bytes(16), 0x0003)));
  CHECK(first.to == steer_to::owner);
  CHECK_EQ(first.core, later.core);
  unsigned differ = 0;
  for (std::uint8_t a = 1; a < 40; ++a) {
    const std::uint8_t src[4] = {10, 0, 1, a};
    differ += steer4(eth_frame(0x0800, ipv4(17, src, us4, bytes(16), 0x0003))).core != later.core;
  }
  CHECK(differ > 10u);
  (void)other;
  CHECK(steer4(eth_frame(0x0800, ipv4(6, them4, us4, ports(1, 80), 0x2000))).to == steer_to::drop);
  CHECK(steer4(eth_frame(0x0800, ipv4(6, them4, us4, bytes(16), 0x0010))).to == steer_to::drop);
  const auto them = v6(1), us = v6(2);
  const auto f6a =
      steer4(eth_frame(0x86dd, ipv6(44, them, us, fragment6(17, 0x0001, ports(5, 6)))));
  const auto f6b = steer4(eth_frame(0x86dd, ipv6(44, them, us, fragment6(17, 0x0100, bytes(16)))));
  CHECK(f6a.to == steer_to::owner);
  CHECK_EQ(f6a.core, f6b.core);
  CHECK(steer4(eth_frame(0x86dd, ipv6(44, them, us, fragment6(6, 0x0001, ports(5, 6))))).to ==
        steer_to::drop);
}

TEST_CASE("steering: malformed and other frames stay on the core they reached") {
  CHECK(steer4(bytes(10)).to == steer_to::this_core);
  CHECK(steer4(eth_frame(0x0800, bytes(19))).to == steer_to::this_core);
  bytes bad = ipv4(6, them4, us4, ports(1, 80));
  bad[0] = std::byte{0x44}; // a header length of 16
  CHECK(steer4(eth_frame(0x0800, bad)).to == steer_to::this_core);
  bytes v6hdr = ipv4(6, them4, us4, ports(1, 80));
  v6hdr[0] = std::byte{0x65};
  CHECK(steer4(eth_frame(0x0800, v6hdr)).to == steer_to::this_core);
  CHECK(steer4(eth_frame(0x0800, ipv4(6, them4, us4, bytes(3)))).to == steer_to::this_core);
  CHECK(steer4(eth_frame(0x0800, ipv4(2, them4, us4, bytes(8)))).to == steer_to::this_core); // IGMP
  CHECK(steer4(eth_frame(0x88cc, bytes(40))).to == steer_to::this_core);                     // LLDP
  // An extension header running past the frame.
  bytes cut = ipv6(0, v6(1), v6(2), bytes(4));
  CHECK(steer4(eth_frame(0x86dd, cut)).to == steer_to::this_core);
  bytes longext = ipv6(0, v6(1), v6(2), bytes(8));
  longext[41] = std::byte{200}; // 1608 bytes of options
  CHECK(steer4(eth_frame(0x86dd, longext)).to == steer_to::this_core);
  // The last one claims more than the frame holds, then names TCP: no ports to read.
  bytes past = ipv6(0, v6(1), v6(2), extension(6, ports(1, 80)));
  past[41] = std::byte{3}; // 32 bytes of options, 28 there
  CHECK(steer4(eth_frame(0x86dd, past)).to == steer_to::this_core);
}

TEST_CASE("steering: a stack given a share takes only ephemeral ports of its share") {
  net::testing::sim_network n(5);
  n.configure = [](net::stack_config& c) {
    c.flow_share = 3;
    c.flow_shares = 4;
  };
  auto& h = n.add_host(2);
  for (int i = 0; i < 200; ++i) {
    const auto p = h.net.next_ephemeral_port({addr(1), static_cast<std::uint16_t>(1000 + i)});
    REQUIRE(p >= 49152);
    CHECK_EQ(p % 4, 3);
  }
}

namespace {
task<void> send_one(net::udp_socket& s, buffer_pool& pool, io::ipv4_endpoint to) {
  auto l = pool.try_acquire();
  l.append(4);
  (void)co_await s.send_to(std::move(l), to);
}
} // namespace

// Review P9D-4: a datagram for an ephemeral port of another core's share (a fragmented
// reply steered by its addresses, say) may be for a socket that core holds: the core it
// reached must not tell the peer the port is unreachable.
TEST_CASE("steering: a datagram for another share's ephemeral port draws no port unreachable") {
  net::testing::sim_network n(6);
  n.configure = [](net::stack_config& c) {
    c.flow_share = 3;
    c.flow_shares = 4;
  };
  auto& core3 = n.add_host(2);
  n.configure = nullptr;
  auto& peer = n.add_host(1);
  fixed_buffer_pool<2048, 8> pool;
  auto s = peer.net.udp_bind(53);
  // Another share's port (49152 % 4 == 0): counted, no error.
  n.ex.spawn(send_one(s, pool, {addr(2), 49152}));
  REQUIRE(n.run_until([&] { return core3.net.stats().udp_no_port == 1; }, seconds(2)));
  CHECK(!n.run_until([&] { return core3.net.stats().icmp_errors_sent != 0; }, seconds(1)));
  // Its own share's port (49155), and a port outside the ephemeral range: unreachable.
  n.ex.spawn(send_one(s, pool, {addr(2), 49155}));
  REQUIRE(n.run_until([&] { return core3.net.stats().icmp_errors_sent == 1; }, seconds(2)));
  n.ex.spawn(send_one(s, pool, {addr(2), 9997})); // 9997 % 4 == 1: no share applies
  REQUIRE(n.run_until([&] { return core3.net.stats().icmp_errors_sent == 2; }, seconds(2)));
  CHECK_EQ(core3.net.stats().udp_no_port, 3u);
}

// Review P9D-7: a share past the count (every ephemeral port then refused: each connect
// fails as if exhausted), and steering split differently from the stacks' shares, are
// refused at once rather than failing later.
TEST_CASE("steering: a share past the count, or steering that disagrees with it, is refused") {
  const auto dies = [](auto body) -> bool {
    const ::pid_t pid = ::fork();
    if (pid < 0)
      return false;
    if (pid == 0) {
      // Quiets the expected abort's message. If /dev/null cannot be opened the message
      // shows and the outcome is the same, so the result is not checked.
      [[maybe_unused]] std::FILE* const quiet = std::freopen("/dev/null", "w", stderr);
      body();
      std::_Exit(0);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
  };
  CHECK(dies([] {
    net::testing::sim_network n(7);
    n.configure = [](net::stack_config& c) {
      c.flow_share = 4;
      c.flow_shares = 4;
    };
    (void)n.add_host(2);
  }));
  CHECK(dies([] {
    net::testing::sim_network n(7);
    n.configure = [](net::stack_config& c) { c.flow_shares = 0; };
    (void)n.add_host(2);
  }));
  // A stack of share 1 of 4, run by a loop that steers over two cores, or as core 2.
  for (const auto& [cores, self] : {std::pair<std::uint16_t, std::uint16_t>{2, 1}, {4, 2}}) {
    CHECK(dies([cores, self] {
      net::testing::sim_network n(7);
      n.configure = [](net::stack_config& c) {
        c.flow_share = 1;
        c.flow_shares = 4;
      };
      auto& h = n.add_host(2);
      fixed_buffer_pool<2048, 4> rx;
      net::steering_stats st;
      const net::flow_steering fs{.key = random::key{1, 2}, .cores = cores};
      io::cancel_source stop; // canceled: the loop would end at once, receiving nothing
      stop.request_cancel();
      auto loop = net::steered_receive_loop(
          h.net, h.port, rx, fs, self, [](std::uint16_t, std::span<const std::byte>, bool) {}, st,
          stop.token());
      loop.handle().resume();
    }));
  }
  // The same, agreeing, runs.
  CHECK(!dies([] {
    net::testing::sim_network n(7);
    n.configure = [](net::stack_config& c) {
      c.flow_share = 1;
      c.flow_shares = 4;
    };
    auto& h = n.add_host(2);
    fixed_buffer_pool<2048, 4> rx;
    net::steering_stats st;
    const net::flow_steering fs{.key = random::key{1, 2}, .cores = 4};
    io::cancel_source stop;
    stop.request_cancel();
    auto loop = net::steered_receive_loop(
        h.net, h.port, rx, fs, 1, [](std::uint16_t, std::span<const std::byte>, bool) {}, st,
        stop.token());
    loop.handle().resume();
  }));
}

namespace {
// Four stacks with one MAC and address (10.0.0.2) behind one port of the simulated segment.
// A distributor takes every frame from that port and sends it to a random core's queue (a
// port on a private segment of that core's): what a multiqueue device whose steering
// ignores flows would do. Each core runs steered_receive_loop on its queue; forwarding
// copies the frame into the owner's stack, as the composition's inbox does across cores.
constexpr std::uint16_t cores = 4;
constexpr std::uint16_t http_port = 80, sink_port = 7000;

struct guest_core {
  explicit guest_core(sim::io_backend& b)
      : seg(b), feed(seg, {{2, 0, 0, 0, 0xfe, 0}}), queue(seg, {{2, 0, 0, 0, 0, 2}}) {}
  sim::ethernet_segment seg;
  sim::packet_port feed, queue;
  fixed_buffer_pool<2048, 256> tx, rx;
  // The connections' buffers, of sim_host::config's default sizes.
  paged_buffer_pool<> tcp_rx{8192}, tcp_tx{8192};
  std::unique_ptr<net::protocol_stack<>> st;
  std::optional<net::tcp_listener> listener;
  net::steering_stats steering;
  unsigned served = 0, opened = 0, forward_drops = 0;
};

struct guest {
  explicit guest(net::flow_steering f) : fs(f) {}
  net::flow_steering fs;
  std::vector<std::unique_ptr<guest_core>> cores;
};

struct forward_to {
  guest* g;
  void operator()(std::uint16_t core, std::span<const std::byte> frame, bool csum) const noexcept {
    auto& c = *g->cores[core];
    vtr::lease l = c.rx.try_acquire();
    if (l.empty()) {
      ++c.forward_drops;
      return;
    }
    l.clear();
    auto out = l.append(static_cast<std::uint32_t>(frame.size()));
    std::memcpy(out.data(), frame.data(), frame.size());
    c.st->input(std::move(l), csum);
  }
};

task<void> distribute(sim::world& w, sim::packet_port& nic, guest& g, buffer_pool& pool,
                      io::cancel_token t) {
  while (!t.requested()) {
    auto c = co_await nic.receive(pool.try_acquire(), t);
    if (!c.status)
      co_return;
    const auto k = static_cast<std::size_t>(w.random().below(cores));
    (void)g.cores[k]->feed.try_transmit(std::move(c.buffer));
  }
}

task<void> serve_core(guest_core& c, std::uint16_t index, buffer_pool& pool) {
  for (;;) {
    auto s = co_await c.listener->accept();
    if (!s)
      co_return;
    auto l = pool.try_acquire();
    const std::string msg = "core " + std::to_string(index) + "\n";
    std::memcpy(l.append(static_cast<std::uint32_t>(msg.size())).data(), msg.data(), msg.size());
    auto w = co_await io::write_all(*s, std::move(l));
    if (w.status)
      ++c.served;
    s->close();
  }
}

task<void> fetch(net::stack& st, buffer_pool& pool, std::string* got) {
  auto s = co_await st.tcp_connect({addr(2), http_port});
  if (!s)
    co_return;
  for (;;) {
    auto c = co_await s->read(pool.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    got->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.bytes().size());
  }
  s->close();
}

// Each core opens a connection to the client's sink and says who it is.
task<void> report_in(guest_core& c, std::uint16_t index, buffer_pool& pool) {
  auto s = co_await c.st->tcp_connect({addr(1), sink_port});
  if (!s)
    co_return;
  auto l = pool.try_acquire();
  l.append(1)[0] = std::byte{static_cast<unsigned char>('0' + index)};
  auto w = co_await io::write_all(*s, std::move(l));
  if (w.status)
    ++c.opened;
  s->close();
}

task<void> hear(net::tcp_stream s, buffer_pool& pool, unsigned (&heard)[cores]) {
  auto c = co_await s.read(pool.try_acquire());
  if (c.status && *c.status == 1) {
    const unsigned k = std::to_integer<unsigned>(c.buffer.bytes()[0]) - '0';
    if (k < cores)
      ++heard[k];
  }
  s.close();
}

// Accepts the cores' connections, each read by a task of its own (one reader in turn would
// let the listen queue overflow when sixteen arrive at once).
task<void> sink(net::stack& st, exec::executor& ex, buffer_pool& pool, unsigned (&heard)[cores]) {
  auto listener = st.tcp_listen(sink_port);
  for (;;) {
    auto s = co_await listener.accept();
    if (!s)
      co_return;
    ex.spawn(hear(std::move(*s), pool, heard));
  }
}

struct outcome {
  int answered = 0, connections = 0;
  unsigned heard[cores] = {};
  unsigned cores_serving = 0;
  std::uint64_t forwarded = 0, broadcast = 0, dropped = 0, resets = 0, forward_drops = 0;
  std::uint64_t arp_requests = 0, fragments = 0;
  bool done = false;
};

outcome run_guest(std::uint64_t seed, bool spread, int connections, sim::link_config link = {}) {
  outcome out;
  // Pools first: they outlive the network and the guest, whose tasks hold their leases.
  fixed_buffer_pool<2048, 64> client_pool, dist_pool;
  fixed_buffer_pool<2048, 64> core_pool;
  // The client holds every fetch and the cores' sixteen connections at once.
  net::testing::basic_sim_network<> n(seed, link, {.connections = 64});
  auto& client = n.add_host(1);
  sim::packet_port nic(n.seg, {{2, 0, 0, 0, 0, 2}});
  guest g({.key = random::key{seed, seed * 7 + 1}, .cores = cores});
  io::cancel_source stop;
  for (std::uint16_t i = 0; i < cores; ++i) {
    g.cores.push_back(std::make_unique<guest_core>(n.b));
    auto& c = *g.cores.back();
    auto cfg =
        net::testing::sim_host::config({{2, 0, 0, 0, 0, 2}}, {addr(2), 24, {}}, seed * 16 + i);
    cfg.flow_share = static_cast<std::uint8_t>(i);
    cfg.flow_shares = cores;
    c.st =
        std::make_unique<net::protocol_stack<>>(cfg, net::stack_limits{}, time::clock_ref(n.clock),
                                                c.tx, net::tcp_pools(c.tcp_rx, c.tcp_tx));
    net::attach_device(*c.st, nic); // every core transmits through the one device
    c.listener.emplace(c.st->tcp_listen(http_port));
  }
  if (spread) {
    n.ex.spawn(distribute(n.w, nic, g, dist_pool, stop.token()));
  } else { // the control: each frame on its owner's queue, as host steering would
    struct owner_feed {
      static task<void> run(sim::packet_port& nic, guest& g, buffer_pool& pool,
                            io::cancel_token t) {
        while (!t.requested()) {
          auto c = co_await nic.receive(pool.try_acquire(), t);
          if (!c.status)
            co_return;
          const auto r = net::steer(g.fs, c.buffer.bytes());
          const std::size_t k = r.to == steer_to::owner ? r.core : 0;
          (void)g.cores[k]->feed.try_transmit(std::move(c.buffer));
        }
      }
    };
    n.ex.spawn(owner_feed::run(nic, g, dist_pool, stop.token()));
  }
  for (std::uint16_t i = 0; i < cores; ++i) {
    auto& c = *g.cores[i];
    n.ex.spawn(net::steered_receive_loop(*c.st, c.queue, c.rx, g.fs, i, forward_to{&g}, c.steering,
                                         stop.token()));
    n.ex.spawn(serve_core(c, i, core_pool));
  }
  n.ex.spawn(sink(client.net, n.ex, client_pool, out.heard));
  // A first fragment of a TCP segment for a guest service, from the wire: dropped by
  // whichever core it reaches, never given to a stack (it would answer with a reset).
  sim::packet_port raw(n.seg, {{2, 0, 0, 0, 0, 0x77}});
  {
    bytes f = eth_frame(0x0800, ipv4(6, them4, us4, ports(4321, http_port), 0x2000));
    std::memcpy(f.data(), "\x02\x00\x00\x00\x00\x02", 6);
    auto l = client_pool.try_acquire();
    l.clear();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    REQUIRE(raw.try_transmit(std::move(l)).has_value());
  }
  std::vector<std::string> got(static_cast<std::size_t>(connections));
  for (auto& s : got)
    n.ex.spawn(fetch(client.net, client_pool, &s));
  for (std::uint16_t i = 0; i < cores; ++i)
    for (int k = 0; k < 4; ++k)
      n.ex.spawn(report_in(*g.cores[i], i, core_pool));

  auto all_done = [&] {
    int answered = 0;
    for (auto& s : got)
      answered += s.size() == 7 && s.starts_with("core ") ? 1 : 0;
    unsigned heard = 0;
    for (unsigned h : out.heard)
      heard += h;
    out.answered = answered;
    return answered == connections && heard == cores * 4;
  };
  const time::instant end = n.w.now() + seconds(120);
  while (!all_done()) {
    bool progress = n.pass();
    for (auto& c : g.cores)
      progress |= c->st->poll();
    if (progress)
      continue;
    time::instant d = n.deadline();
    for (auto& c : g.cores)
      d = std::min(d, c->st->next_deadline());
    if ((d == time::instant::max() && n.w.pending_events() == 0) ||
        std::min(d, n.w.next_event()) > end)
      break;
    n.w.wait(d);
  }
  out.done = all_done();
  out.connections = connections;
  for (auto& c : g.cores) {
    out.cores_serving += c->served > 0 ? 1 : 0;
    out.forwarded += c->steering.forwarded;
    out.broadcast += c->steering.broadcast;
    out.dropped += c->steering.dropped;
    out.resets += c->st->stats().tcp_resets_sent;
    out.arp_requests += c->st->stats().arp_requests;
    // Received or dropped (these stacks reassemble nothing): any count means one saw it.
    out.fragments += c->st->stats().fragments_received + c->st->stats().fragments_dropped;
    out.forward_drops += c->forward_drops;
  }
  // Stop: the loops end on cancellation; the listeners close; leases go back.
  stop.request_cancel();
  for (auto& c : g.cores)
    c->listener.reset();
  for (int i = 0; i < 2000 && (n.pass() || n.w.pending_events() > 0); ++i) {
    for (auto& c : g.cores)
      c->st->poll();
    if (!n.pass())
      n.w.wait(n.w.next_event());
  }
  return out;
}

void report(const char* what, const outcome& o) {
  std::printf("%s: %d/%d answered, heard %u %u %u %u, %u cores serving, forwarded %llu, "
              "broadcast %llu, resets %llu\n",
              what, o.answered, o.connections, o.heard[0], o.heard[1], o.heard[2], o.heard[3],
              o.cores_serving, static_cast<unsigned long long>(o.forwarded),
              static_cast<unsigned long long>(o.broadcast),
              static_cast<unsigned long long>(o.resets));
}
} // namespace

TEST_CASE("steering: four stacks on one address serve and connect with frames on random queues") {
  const auto o = run_guest(11, true, 32);
  report("random queues", o);
  CHECK(o.done);
  CHECK_EQ(o.answered, 32);
  for (unsigned h : o.heard)
    CHECK_EQ(h, 4u); // each core's own connections out, replies steered back by port
  CHECK_EQ(o.cores_serving, 4u);
  CHECK(o.forwarded > 100u); // most frames reached the wrong core first
  CHECK(o.broadcast > 0u);   // ARP replies for each core's resolution
  // Each core asked once at most: the reply reached it whichever queue it came in on.
  CHECK(o.arp_requests <= cores);
  CHECK_EQ(o.dropped, 1u);   // the TCP fragment
  CHECK_EQ(o.fragments, 0u); // which no stack saw
  CHECK_EQ(o.resets, 0u);    // no core answered another's segment
  CHECK_EQ(o.forward_drops, 0u);
}

TEST_CASE("steering: the same over a lossy, reordering link") {
  sim::link_config link;
  link.loss = 0.02;
  link.jitter = microseconds(300);
  for (std::uint64_t seed : {3, 4}) {
    const auto o = run_guest(seed, true, 12, link);
    report("lossy", o);
    CHECK(o.done);
    CHECK_EQ(o.answered, 12);
    CHECK_EQ(o.resets, 0u);
    CHECK(o.dropped <= 1u); // the fragment, unless the link lost it
  }
}

TEST_CASE("steering: frames delivered on their owner's queue need no forwarding") {
  const auto o = run_guest(12, false, 12);
  report("owner queues", o);
  CHECK(o.done);
  CHECK_EQ(o.forwarded, 0u);
  CHECK(o.broadcast > 0u);
}
