// Per-packet and per-poll costs of net::stack, driven directly (no simulator): frames are
// built once and fed to stack::input; transmitted frames are dropped by a sink. The
// connection-count variants check that lookup and poll work do not grow with the number of
// connections (phase 6b: per-poll work proportional to events, not slots).
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/net/receive_spread.hpp>
#include <vtr/net/segmentation.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

namespace {
const io::mac_address host_mac{{0x02, 0, 0, 0, 0, 0x01}}, peer_mac{{0x02, 0, 0, 0, 0, 0x02}};
const io::ipv4_address host_ip = io::ipv4_address::from_octets(10, 0, 0, 1),
                       peer_ip = io::ipv4_address::from_octets(10, 0, 0, 2);

struct fixed_clock {
  time::instant t{1'000'000'000};
  time::instant now() const noexcept { return t; }
};

struct sink {
  std::uint64_t frames = 0;
  std::vector<std::byte> last; // the last frame, when capture is on
  bool capture = false;
  static io::result<void> transmit(void* ctx, vtr::lease f, std::uint32_t) noexcept {
    auto* s = static_cast<sink*>(ctx);
    ++s->frames;
    if (s->capture) {
      auto b = f.bytes();
      s->last.assign(b.begin(), b.end());
    }
    return {};
  }
};

std::vector<std::byte> tcp_frame(const tcp::segment& s) {
  const std::size_t tl = tcp::header_length(s) + s.payload.size();
  std::vector<std::byte> f(14 + 20 + tl);
  ethernet::write(f, {host_mac, peer_mac, ethernet::type_ipv4});
  ip::header h;
  h.total_length = static_cast<std::uint16_t>(20 + tl);
  h.protocol = ip::proto::tcp;
  h.source = peer_ip;
  h.destination = host_ip;
  ip::write(std::span(f).subspan(14), h);
  auto seg = std::span(f).subspan(34);
  if (!s.payload.empty())
    std::memcpy(seg.data() + tcp::header_length(s), s.payload.data(), s.payload.size());
  tcp::write(seg, s, peer_ip, host_ip);
  return f;
}

task<void> accept_all(net::tcp_listener& l, std::vector<net::tcp_stream>& out,
                      io::cancel_token stop) {
  for (;;) {
    auto s = co_await l.accept(stop);
    if (!s)
      co_return;
    out.push_back(std::move(*s));
  }
}

// A stack with `n` established connections to port 80 from peer ports 40000.., and the
// frame of a pure ACK on the last one.
struct fixture {
  fixed_clock clock;
  sink out;
  fixed_buffer_pool<2048, 64> tx, rx;
  net::stack_config cfg = config();
  paged_buffer_pool<> tcp_rx{cfg.tcp_rx_buffer}, tcp_tx{cfg.tcp_tx_buffer};
  alignas(net::protocol_stack<>) std::byte storage[sizeof(net::protocol_stack<>)];
  net::protocol_stack<>* st;
  std::optional<net::tcp_listener> listener;
  std::vector<net::tcp_stream> accepted;
  io::cancel_source stop;
  std::vector<std::byte> ack;

  static net::stack_config config() {
    net::stack_config c{.secret = random::key{1, 2}};
    c.mac = host_mac;
    c.ip = {host_ip, 24, {}};
    return c;
  }
  explicit fixture(unsigned n) {
    st = new (storage) net::protocol_stack<>(cfg, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
    st->attach(&sink::transmit, &out, {});
    // Teach the stack the peer's MAC so replies leave at once.
    std::vector<std::byte> arp(60);
    ethernet::write(arp, {host_mac, peer_mac, ethernet::type_arp});
    ethernet::write_arp(std::span(arp).subspan(14),
                        {ethernet::arp_op::reply, peer_mac, peer_ip, host_mac, host_ip});
    feed(arp);
    listener.emplace(st->tcp_listen(80));
    accepted.reserve(n);
    const bool started = start_detached(accept_all(*listener, accepted, stop.token()));
    VTR_ASSERT(started);
    for (unsigned i = 0; i < n; ++i) {
      tcp::segment syn;
      syn.source_port = static_cast<std::uint16_t>(40000 + i);
      syn.destination_port = 80;
      syn.sequence = tcp::seq{1000};
      syn.flags = tcp::flag::syn;
      syn.window = 65535;
      syn.mss = 1460;
      out.capture = true;
      feed(tcp_frame(syn));
      out.capture = false;
      auto synack = tcp::parse(std::span(out.last).subspan(34), host_ip, peer_ip, false);
      tcp::segment a;
      a.source_port = syn.source_port;
      a.destination_port = 80;
      a.sequence = tcp::seq{1001};
      a.acknowledgment = synack->sequence + 1;
      a.flags = tcp::flag::ack;
      a.window = 65535;
      ack = tcp_frame(a);
      feed(ack);
      st->poll(); // the accept loop takes it
    }
  }
  ~fixture() {
    stop.request_cancel();
    st->poll();
    accepted.clear();
    listener.reset();
    st->~protocol_stack();
  }
  void feed(std::span<const std::byte> f) {
    auto frame = rx.try_acquire();
    std::memcpy(frame.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st->input(std::move(frame));
  }
};

void ack_input(std::uint64_t iters, unsigned conns) {
  fixture fx(conns);
  for (std::uint64_t i = 0; i < iters; ++i)
    fx.feed(fx.ack); // a duplicate pure ACK: lookup, checksum, no state change
  bench::do_not_optimize(fx.st->stats().rx_frames);
}

void idle_poll(std::uint64_t iters, unsigned conns) {
  fixture fx(conns);
  for (std::uint64_t i = 0; i < iters; ++i) {
    fx.clock.t.ns += 1000;
    bench::do_not_optimize(fx.st->poll());
  }
}
} // namespace

BENCHMARK("netstack: TCP pure ACK input, 1 connection", n) { ack_input(n, 1); }
BENCHMARK("netstack: TCP pure ACK input, 32 connections", n) { ack_input(n, 32); }
BENCHMARK("netstack: poll, 1 idle connection", n) { idle_poll(n, 1); }
BENCHMARK("netstack: poll, 32 idle connections", n) { idle_poll(n, 32); }

BENCHMARK("netstack: ARP request for us, reply sent", n) {
  fixture fx(0);
  std::vector<std::byte> req(60);
  ethernet::write(req, {io::mac_address::broadcast(), peer_mac, ethernet::type_arp});
  ethernet::write_arp(std::span(req).subspan(14),
                      {ethernet::arp_op::request, peer_mac, peer_ip, {}, host_ip});
  for (std::uint64_t i = 0; i < n; ++i)
    fx.feed(req);
  bench::do_not_optimize(fx.out.frames);
}

BENCHMARK("netstack: TCP segment to no connection, RST sent", n) {
  fixture fx(0);
  tcp::segment s;
  s.source_port = 5555;
  s.destination_port = 81;
  s.sequence = tcp::seq{1};
  s.acknowledgment = tcp::seq{1};
  s.flags = tcp::flag::ack;
  auto f = tcp_frame(s);
  for (std::uint64_t i = 0; i < n; ++i)
    fx.feed(f);
  bench::do_not_optimize(fx.out.frames);
}

BENCHMARK("netstack: UDP 64-byte datagram out (IPv4, UDP checksum, transmit)", n) {
  fixture fx(0);
  auto sock = fx.st->udp_bind(5000);
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = fx.rx.try_acquire(); // the payload; the stack copies it into a frame
    l.append(64);
    auto r = sock.send_to(std::move(l), {peer_ip, 6000}).await_resume();
    bench::do_not_optimize(r.status);
  }
  bench::do_not_optimize(fx.out.frames);
}

// Flow steering (net/steering.hpp): the classification every received frame of a
// multiqueue composition takes, here a TCP segment to a service port among four cores.
template <class Rule>
void steer_tcp(std::uint64_t n, const Rule& rule) {
  tcp::segment s;
  s.source_port = 40000;
  s.destination_port = 80;
  s.flags = tcp::flag::ack;
  const auto f = tcp_frame(s);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(f.data());
    bench::do_not_optimize(net::steer(rule, f).core);
  }
}
BENCHMARK("netstack: steer a TCP frame (4 cores)", n) {
  steer_tcp(n, net::flow_steering{random::key{3, 4}, 4});
}
// The same by the rule of a card that spreads frames itself (net/receive_spread.hpp).
BENCHMARK("netstack: steer a TCP frame by a card's hash (4 cores)", n) {
  net::receive_spread::key_type key;
  for (std::size_t i = 0; i < key.size(); ++i)
    key[i] = static_cast<std::byte>(i * 73 + 41);
  steer_tcp(n, net::receive_spread(key, 4));
}

// Software segmentation (net/segmentation.hpp, what the simulated offload device runs):
// a 64000-byte TCP payload cut into 1460-byte segments with their checksums.
BENCHMARK("netstack: software segmentation of a 64000-byte TCP frame (44 segments)", n) {
  tcp::segment s;
  s.source_port = 80;
  s.destination_port = 40000;
  s.flags = tcp::flag::ack | tcp::flag::psh;
  std::vector<std::byte> payload(64000, std::byte{0x5a});
  s.payload = payload;
  const auto f = tcp_frame(s);
  std::vector<std::byte> scratch(2048);
  std::uint64_t pieces = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    if (!net::segment_tcp_frame(f, 1460, scratch, [&](std::span<const std::byte> p) {
          ++pieces;
          bench::do_not_optimize(p.data());
        }))
      __builtin_trap();
  bench::do_not_optimize(pieces);
}

// SYN cookies (RFC 4987 3.6): every slot busy, so a SYN is answered with a cookie
// SYN-ACK; and an ACK carrying a forged cookie, checked and reset.
BENCHMARK("netstack: SYN to a full stack, SYN cookie sent", n) {
  fixture fx(net::stack_limits{}.connections);
  tcp::segment syn;
  syn.source_port = 50000;
  syn.destination_port = 80;
  syn.sequence = tcp::seq{7000};
  syn.flags = tcp::flag::syn;
  syn.window = 65535;
  syn.mss = 1460;
  const auto f = tcp_frame(syn);
  const auto before = fx.st->stats().tcp_syn_cookies_sent;
  for (std::uint64_t i = 0; i < n; ++i)
    fx.feed(f);
  if (fx.st->stats().tcp_syn_cookies_sent - before != n)
    __builtin_trap(); // not the cookie path
}

// A stack whose connection limit is `limit`, holding `fill` half-open connections from SYNs
// of distinct peers behind the gateway (SYN cookies off, so a SYN at a full table evicts the
// oldest half-open one): what a SYN and an open cost at a full table of a large limit
// against an empty one (decision 0113 item 15: nothing per SYN or per open is linear in the
// limit). The TCP buffers are leases of the smallest size a pool takes (a free buffer holds
// its pool's list node), so a million connections hold their slots (about 2 KB each) and
// 128 MB of buffers.
struct big_table {
  fixed_clock clock;
  sink out;
  fixed_buffer_pool<2048, 64> tx, rx;
  paged_buffer_pool<> tcp_rx{buffer_pool::alignment}, tcp_tx{buffer_pool::alignment};
  std::unique_ptr<net::protocol_stack<>> st;
  std::optional<net::tcp_listener> listener;
  std::uint32_t next_peer = 0; // the next SYN's peer: a fresh four-tuple each time

  big_table(std::size_t limit, std::size_t fill) {
    net::stack_config cfg{.secret = random::key{1, 2}};
    cfg.mac = host_mac;
    cfg.ip = {host_ip, 24, peer_ip}; // the peers are off the link, through 10.0.0.2
    cfg.tcp_rx_buffer = cfg.tcp_tx_buffer = buffer_pool::alignment;
    cfg.syn_cookies = false;
    const net::stack_limits limits{.connections = limit};
    st = std::make_unique<net::protocol_stack<>>(cfg, limits, time::clock_ref(clock), tx,
                                                 net::tcp_pools(tcp_rx, tcp_tx));
    st->attach(&sink::transmit, &out, {});
    std::vector<std::byte> arp(60);
    ethernet::write(arp, {host_mac, peer_mac, ethernet::type_arp});
    ethernet::write_arp(std::span(arp).subspan(14),
                        {ethernet::arp_op::reply, peer_mac, peer_ip, host_mac, host_ip});
    feed(arp);
    listener.emplace(st->tcp_listen(80));
    for (std::size_t i = 0; i < fill; ++i)
      syn();
    if (st->connections_in_use() != fill)
      __builtin_trap();
  }
  void feed(std::span<const std::byte> f) {
    auto frame = rx.try_acquire();
    std::memcpy(frame.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st->input(std::move(frame));
  }
  // A SYN to port 80 from a peer not seen before (172.16.0.0/12, 50,000 ports an address).
  void syn() {
    const std::uint32_t k = next_peer++;
    tcp::segment s;
    s.source_port = static_cast<std::uint16_t>(10000 + k % 50000);
    s.destination_port = 80;
    s.sequence = tcp::seq{7000};
    s.flags = tcp::flag::syn;
    s.window = 65535;
    s.mss = 1460;
    auto f = tcp_frame(s);
    ip::header h;
    h.total_length = static_cast<std::uint16_t>(f.size() - 14);
    h.protocol = ip::proto::tcp;
    h.source = io::ipv4_address{0xac100000u + k / 50000};
    h.destination = host_ip;
    ip::write(std::span(f).subspan(14), h);
    tcp::write(std::span(f).subspan(34), s, h.source, host_ip);
    feed(f);
  }
  // An active open, abandoned at once (the connect awaiter's destructor aborts it and frees
  // its slot).
  void open_and_abandon() {
    auto c = st->tcp_connect({io::ipv4_address::from_octets(172, 31, 0, 1), 443});
    if (c.await_ready()) // the SYN went out; it waits for the SYN-ACK
      __builtin_trap();
  }
};

// The full table, built once (a million SYNs take seconds) and kept full by each
// benchmark that uses it. A SYN at it evicts the oldest half-open connection, checked once
// here: stats() walks every connection, so a check in the measured loop would time it.
big_table& full_table() {
  static big_table t(bench::size<std::size_t>(10'000, 1'000'000),
                     bench::size<std::size_t>(10'000, 1'000'000));
  static const bool evicts = [] {
    const auto before = t.st->stats().tcp_syn_evicted;
    t.syn();
    return t.st->stats().tcp_syn_evicted == before + 1;
  }();
  if (!evicts)
    __builtin_trap(); // not the eviction path
  return t;
}

BENCHMARK("netstack: SYN at an empty table of 1,000,000 slots", n) {
  big_table t(bench::size<std::size_t>(10'000, 1'000'000), 0);
  for (std::uint64_t i = 0; i < n; ++i)
    t.syn();
  if (t.st->connections_in_use() != n)
    __builtin_trap();
}

BENCHMARK("netstack: SYN at a full table of 1,000,000 slots (the oldest evicted)", n) {
  big_table& t = full_table();
  for (std::uint64_t i = 0; i < n; ++i)
    t.syn();
  if (t.st->connections_in_use() != t.st->limits().connections)
    __builtin_trap(); // the table stays full
}

// An open and its abandonment, then a SYN; at a full table the open evicts the oldest
// half-open connection and the SYN takes the slot the abandoned open gave back.
BENCHMARK("netstack: open, abandon and a SYN at an empty table of 1,000,000 slots", n) {
  big_table t(bench::size<std::size_t>(10'000, 1'000'000), 0);
  for (std::uint64_t i = 0; i < n; ++i) {
    t.open_and_abandon();
    t.syn();
  }
  if (t.st->connections_in_use() != n)
    __builtin_trap();
}

BENCHMARK("netstack: open, abandon and a SYN at a full table of 1,000,000 slots", n) {
  big_table& t = full_table();
  for (std::uint64_t i = 0; i < n; ++i) {
    t.open_and_abandon();
    t.syn();
  }
  if (t.st->connections_in_use() != t.st->limits().connections)
    __builtin_trap(); // the table stays full
}

BENCHMARK("netstack: ACK with a forged SYN cookie, checked and reset", n) {
  fixture fx(0);
  tcp::segment a;
  a.source_port = 50001;
  a.destination_port = 80;
  a.sequence = tcp::seq{7001};
  a.acknowledgment = tcp::seq{0x12345678};
  a.flags = tcp::flag::ack;
  a.window = 65535;
  const auto f = tcp_frame(a);
  for (std::uint64_t i = 0; i < n; ++i)
    fx.feed(f);
  bench::do_not_optimize(fx.out.frames);
}

VTR_BENCH_MAIN
