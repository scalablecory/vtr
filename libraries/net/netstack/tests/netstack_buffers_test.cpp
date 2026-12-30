// netstack_ipv4_test: the connections' buffers (decision 0113 item 8), leased from the
// stack's receive and send pools when a slot is taken and returned when it is freed; a
// refused lease with nobody who gives way is exhaustion: a SYN dropped or answered with a
// cookie, an open's no_buffer_space (see ipv4_test.hpp; who gives way: netstack_room_test.cpp).
#include "ipv4_test.hpp"

#include <optional>
#include <vtr/testing/panics.hpp>

namespace {

// The system pages, or none while `*refuse` is set: a pool over it cannot grow then.
struct refusing_pages {
  bool* refuse = nullptr;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return *refuse ? nullptr : alloc::pages::allocate(bytes, align);
  }
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    alloc::pages::deallocate(run, bytes, align);
  }
};
static_assert(alloc::allocator<refusing_pages>);

// A stack listening on port 80, fed frames from a raw peer (addr(99)), whose connections'
// buffers come from pools that refuse to grow while `refuse_rx` or `refuse_tx` is set.
struct pooled_stack {
  bool refuse_rx = false, refuse_tx = false;
  fixed_clock clock;
  fixed_buffer_pool<2048, 16> tx, rx;
  net::stack_config cfg;
  paged_buffer_pool<refusing_pages> tcp_rx{1024, refusing_pages{&refuse_rx}};
  paged_buffer_pool<refusing_pages> tcp_tx{2048, refusing_pages{&refuse_tx}};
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

// What a tcp_connect from `s` ended with at once (no_buffer_space when it found no slot or
// buffer); nullopt while it is in progress.
std::optional<io::error> open_at_once(pooled_stack& s) {
  auto open = s.st->tcp_connect({addr(99), 80});
  if (!open.await_ready())
    return std::nullopt;
  const auto opened = open.await_resume();
  return opened ? io::error{} : opened.error();
}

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

TEST_CASE("netstack: a SYN whose receive buffer is refused is dropped and counted, its slot "
          "left free, and its retransmission served once the pool gives") {
  pooled_stack s(/*syn_cookies=*/false);
  s.refuse_rx = true;
  const std::size_t sent = s.out.frames.size();
  s.syn(0);
  CHECK_EQ(s.st->connections_in_use(), 0u);
  CHECK_EQ(s.st->stats().tcp_syn_dropped, 1u);
  CHECK_EQ(s.out.frames.size(), sent); // no SYN-ACK
  CHECK_EQ(s.tcp_rx.stats().acquire_failures, 1u);
  CHECK_EQ(s.tcp_tx.slabs().taken, 0u); // no send buffer asked for it
  s.refuse_rx = false;
  s.syn(0); // the client retransmits
  CHECK_EQ(s.st->connections_in_use(), 1u);
  CHECK(s.last_segment().flags == (tcp::flag::syn | tcp::flag::ack));
}

TEST_CASE("netstack: a SYN whose send buffer is refused is dropped, and its receive buffer goes "
          "back") {
  pooled_stack s(/*syn_cookies=*/false);
  s.refuse_tx = true;
  s.syn(0);
  CHECK_EQ(s.st->connections_in_use(), 0u);
  CHECK_EQ(s.st->stats().tcp_syn_dropped, 1u);
  CHECK_EQ(s.tcp_tx.stats().acquire_failures, 1u);
  CHECK_EQ(s.tcp_rx.stats().live_bytes, 0u);
  s.refuse_tx = false;
  s.syn(0);
  CHECK_EQ(s.st->connections_in_use(), 1u);
}

TEST_CASE("netstack: with SYN cookies, a SYN whose buffers are refused is answered with a "
          "cookie, whose ACK makes the connection once the pools give") {
  pooled_stack s(/*syn_cookies=*/true);
  s.refuse_rx = true;
  s.syn(0);
  CHECK_EQ(s.st->connections_in_use(), 0u);
  CHECK_EQ(s.st->stats().tcp_syn_cookies_sent, 1u);
  const tcp::segment synack = s.last_segment();
  REQUIRE(synack.flags == (tcp::flag::syn | tcp::flag::ack));
  const auto ack = [&] {
    s.feed(tcp_frame(s.cfg.mac, addr(2), 5000, 1, synack.sequence.v + 1, tcp::flag::ack));
  };
  ack(); // still refused: dropped and counted, the cookie still valid for the next try
  CHECK_EQ(s.st->connections_in_use(), 0u);
  CHECK_EQ(s.st->stats().tcp_syn_cookies_accepted, 0u);
  CHECK_EQ(s.st->stats().tcp_syn_dropped, 1u);
  s.refuse_rx = false;
  ack();
  CHECK_EQ(s.st->connections_in_use(), 1u);
  CHECK_EQ(s.st->stats().tcp_syn_cookies_accepted, 1u);
  CHECK_EQ(s.st->stats().tcp_syn_dropped, 1u);
}

TEST_CASE("netstack: an open whose buffers are refused ends with no_buffer_space") {
  pooled_stack s(/*syn_cookies=*/true);
  s.refuse_rx = true;
  CHECK(open_at_once(s) == io::error::no_buffer_space);
  CHECK_EQ(s.st->connections_in_use(), 0u);
  s.refuse_rx = false;
  s.refuse_tx = true;
  CHECK(open_at_once(s) == io::error::no_buffer_space);
  CHECK_EQ(s.st->connections_in_use(), 0u);
  CHECK_EQ(s.tcp_rx.stats().live_bytes, 0u); // the receive buffer it took went back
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
