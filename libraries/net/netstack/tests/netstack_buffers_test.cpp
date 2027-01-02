// netstack_ipv4_test: the connections' buffers (decision 0113 item 8), leased from the
// stack's receive and send pools when a slot is taken and returned when it is freed
// (see ipv4_test.hpp).
#include "ipv4_test.hpp"

#include <optional>
#include <vtr/testing/panics.hpp>

namespace {

// A stack listening on port 80, fed frames from a raw peer (addr(99)), with the pools that its
// connections' buffers come from.
struct pooled_stack {
  fixed_clock clock;
  fixed_buffer_pool<2048, 16> tx, rx;
  net::stack_config cfg;
  paged_buffer_pool<> tcp_rx{1024}, tcp_tx{2048};
  capture_sink out;
  std::optional<net::protocol_stack<>> st;
  std::optional<net::tcp_listener> listener;

  explicit pooled_stack(bool syn_cookies) : cfg(config(syn_cookies)) {
    st.emplace(cfg, net::stack_limits{.connections = 4}, time::clock_ref(clock), tx,
               net::tcp_pools(tcp_rx, tcp_tx));
    st->attach(&capture_sink::transmit, &out, {});
    feed(arp_reply_to(cfg.mac, addr(2)));
    listener.emplace(st->tcp_listen(80));
  }
  ~pooled_stack() {
    listener.reset();
    st.reset();
  }
  static net::stack_config config(bool syn_cookies) {
    net::stack_config c{.secret = random::key{9, 10}};
    c.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
    c.ip = {addr(2), 24, {}};
    c.tcp_rx_buffer = 1024;
    c.tcp_tx_buffer = 2048;
    c.syn_cookies = syn_cookies;
    return c;
  }
  void feed(const std::vector<std::byte>& f) {
    auto frame = rx.try_acquire();
    std::memcpy(frame.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st->input(std::move(frame));
  }
  void syn(std::uint16_t i) {
    feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(5000 + i), 1000u * i));
  }
  void reset(std::uint16_t i) {
    feed(tcp_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(5000 + i), 1000u * i + 1, 0,
                   tcp::flag::rst));
  }
  // The last frame sent, as a TCP segment from addr(2).
  [[nodiscard]] tcp::segment last_segment() const {
    REQUIRE(!out.frames.empty());
    const auto seg = tcp::parse(std::span(out.frames.back()).subspan(34), addr(2), addr(99), true);
    REQUIRE(seg.has_value());
    return *seg;
  }
};

} // namespace

TEST_CASE("netstack: each connection leases a receive and a send buffer from the stack's pools "
          "and returns both when its slot is freed") {
  pooled_stack s(/*syn_cookies=*/false);
  CHECK_EQ(s.tcp_rx.stats().live_bytes, 0u); // an idle stack holds no connection buffer
  CHECK_EQ(s.tcp_rx.slabs().slabs, 0u);
  s.syn(0);
  s.syn(1);
  CHECK_EQ(s.st->connections_in_use(), 2u);
  CHECK_EQ(s.tcp_rx.stats().live_bytes, 2u * 1024);
  CHECK_EQ(s.tcp_tx.stats().live_bytes, 2u * 2048);
  CHECK(s.last_segment().flags == (tcp::flag::syn | tcp::flag::ack));
  s.reset(0);
  CHECK_EQ(s.st->connections_in_use(), 1u);
  CHECK_EQ(s.tcp_rx.stats().live_bytes, 1024u);
  CHECK_EQ(s.tcp_tx.stats().live_bytes, 2048u);
  s.reset(1);
  CHECK_EQ(s.tcp_rx.stats().live_bytes, 0u);
  CHECK_EQ(s.tcp_tx.stats().live_bytes, 0u);
}

TEST_CASE("netstack: a stack with TCP whose pools are missing or hold smaller buffers than its "
          "configuration is refused") {
  const auto build = [](std::uint32_t rx_size, std::uint32_t tx_size, bool pools) {
    fixed_clock clock;
    fixed_buffer_pool<2048, 4> tx;
    paged_buffer_pool<> tcp_rx(rx_size), tcp_tx(tx_size);
    const net::stack_config cfg = pooled_stack::config(false); // 1024 and 2048 bytes
    net::protocol_stack<> st(cfg, {}, time::clock_ref(clock), tx,
                             pools ? net::tcp_pools(tcp_rx, tcp_tx) : net::tcp_pools());
  };
  CHECK(vtr::testing::panics([&] { build(1023, 2048, true); }));
  CHECK(vtr::testing::panics([&] { build(1024, 2047, true); }));
  CHECK(vtr::testing::panics([&] { build(1024, 2048, false); }));
  CHECK(!vtr::testing::panics([&] { build(1024, 2048, true); }));
}

TEST_CASE("netstack: tcp_buffer_pools sizes its receive and send pools from the configuration "
          "and a stack accepts them") {
  const net::stack_config cfg = pooled_stack::config(false); // 1024 and 2048 bytes
  net::tcp_buffer_pools<> pools(cfg);
  CHECK_EQ(pools.rx.buffer_size(), cfg.tcp_rx_buffer);
  CHECK_EQ(pools.tx.buffer_size(), cfg.tcp_tx_buffer);
  const net::tcp_pools p = pools.pools();
  CHECK(p.rx == &pools.rx);
  CHECK(p.tx == &pools.tx);
  fixed_clock clock;
  fixed_buffer_pool<2048, 4> tx;
  CHECK(!vtr::testing::panics(
      [&] { net::protocol_stack<> st(cfg, {}, time::clock_ref(clock), tx, pools.pools()); }));
}
