// netstack_test's shared fixture: two hosts on a simulated link with native TCP between
// them (stream_fixture), for netstack_test.cpp and netstack_owned_test.cpp.
#pragma once

#include <vtr/net/testing/sim_network.hpp>

#include <cstddef>
#include <cstring>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/net/device.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

// The stack a failed connect also prints the counters of (set by the case that wants them).
inline net::stack* g_b = nullptr;
inline void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 r.suite_case ? r.suite_case : "?", r.expr, r.line);
}

// Hosts 1 and 2 on one link; connect() opens a TCP connection from the first to the second.
struct stream_fixture {
  using stream_type = net::tcp_stream;
  explicit stream_fixture(std::uint64_t seed = 1, sim::link_config link = {},
                          std::uint32_t largest_window = 8192, std::uint32_t tx_buffer = 8192)
      : n(seed, link) {
    n.tcp_largest_window = largest_window;
    n.tcp_tx_buffer = tx_buffer;
    n.add_host(1);
    n.add_host(2);
  }
  // Declared first, destroyed last: a closed stream's connection can still hold an owned
  // write's lease (until its bytes are acknowledged) when the test ends.
  fixed_buffer_pool<2048, 512> pool;
  sim_network n;
  std::uint16_t port = 7000;

  static task<void> do_accept(net::tcp_listener& l, net::tcp_stream* out) {
    auto s = co_await l.accept();
    if (!s)
      std::fprintf(stderr, "accept: %s\n", io::to_string(s.error()).data());
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  static task<void> do_connect(net::stack& st, io::ipv4_endpoint to, net::tcp_stream* out) {
    io::outcome<net::tcp_stream> s{std::unexpected(io::error::io_failure)};
    try {
      s = co_await st.tcp_connect(to);
    } catch (const vtr::failure& f) {
      s = std::unexpected(f.code());
    }
    if (!s) {
      std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
      auto& x = st.stats();
      std::fprintf(stderr,
                   "A: tx %llu txdrop %llu nobuf %llu arpreq %llu pend_drop %llu rx %llu rxdrop "
                   "%llu badtcp %llu\n",
                   (unsigned long long)x.tx_frames, (unsigned long long)x.tx_dropped,
                   (unsigned long long)x.no_buffer, (unsigned long long)x.arp_requests,
                   (unsigned long long)x.arp_pending_dropped, (unsigned long long)x.rx_frames,
                   (unsigned long long)x.rx_dropped, (unsigned long long)x.bad_tcp);
      if (g_b) {
        auto& y = g_b->stats();
        std::fprintf(stderr,
                     "B: tx %llu rx %llu rxdrop %llu badip %llu badtcp %llu syndrop %llu rst %llu "
                     "arprep %llu\n",
                     (unsigned long long)y.tx_frames, (unsigned long long)y.rx_frames,
                     (unsigned long long)y.rx_dropped, (unsigned long long)y.bad_ip,
                     (unsigned long long)y.bad_tcp, (unsigned long long)y.tcp_syn_dropped,
                     (unsigned long long)y.tcp_resets_sent, (unsigned long long)y.arp_replies);
      }
    }
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<net::tcp_stream, net::tcp_stream>> connect() {
    auto listener = n.hosts[1]->net.tcp_listen(++port);
    net::tcp_stream a, b;
    co_await when_all(do_accept(listener, &b), do_connect(n.hosts[0]->net, {addr(2), port}, &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto buf = pool.try_acquire();
    VTR_ASSERT(!buf.empty());
    return buf;
  }
  bool run(task<void> t) { return n.run(std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};
