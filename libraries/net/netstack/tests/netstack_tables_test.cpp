// netstack_ipv4_test: the stack's tables (decision 0113 item 15): run-time limits checked
// against the protocols linked, one run from the page source taken at construction and
// given back at destruction, a refused run thrown as out_of_space (see ipv4_test.hpp).
#include "ipv4_test.hpp"

#include <limits>
#include <vtr/io/testing/thrown.hpp>

namespace {

// What a logged_pages source was asked for and gave back.
struct page_log {
  std::size_t taken = 0, given = 0;             // runs
  std::size_t bytes = 0, align = 0;             // the last run taken
  std::size_t given_bytes = 0, given_align = 0; // the last run given back
  bool refuse = false;
};
// A page source over the system pages that records its calls in a log, or refuses.
struct logged_pages {
  page_log* log = nullptr;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (log->refuse)
      return nullptr;
    ++log->taken;
    log->bytes = bytes;
    log->align = align;
    return alloc::pages::allocate(bytes, align);
  }
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    ++log->given;
    log->given_bytes = bytes;
    log->given_align = align;
    alloc::pages::deallocate(run, bytes, align);
  }
};
static_assert(alloc::allocator<logged_pages>);

net::stack_config tables_config() {
  net::stack_config c{.secret = random::key{7, 8}};
  c.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  c.ip = {addr(2), 24, {}};
  c.tcp_rx_buffer = c.tcp_tx_buffer = 1024;
  return c;
}

// Builds a logged stack and lets it go: through a volatile pointer, so the throws it may
// raise are not proven away.
void build_logged(page_log* log, const net::stack_limits* limits) {
  fixed_clock clock;
  fixed_buffer_pool<2048, 4> tx;
  const net::stack_config cfg = tables_config();
  std::vector<std::byte> mem(net::stack::tcp_memory_needed(*limits, cfg));
  net::protocol_stack<net::stack_protocols{}, logged_pages> st(cfg, *limits, time::clock_ref(clock),
                                                               tx, mem, logged_pages{log});
}
void (*volatile build_logged_ptr)(page_log*, const net::stack_limits*) = &build_logged;

// What table_bytes<P> threw for `limits` (thrown::none: it accepted them); `coded` set to
// whether its code was invalid_argument.
template <net::stack_protocols P>
io::testing::thrown refusal(const net::stack_limits& limits, bool* coded = nullptr) {
  std::size_t (*volatile table_bytes)(const net::stack_limits&) = &net::stack::table_bytes<P>;
  try {
    (void)table_bytes(limits);
  } catch (const vtr::failure& f) {
    if (coded != nullptr)
      *coded = f.code() == io::error::invalid_argument;
    return io::testing::kind_of(f);
  }
  return io::testing::thrown::none;
}

} // namespace

TEST_CASE("netstack: a stack's tables are one run from its page source, given back when it "
          "is destroyed") {
  const net::stack_limits limits{.connections = 64, .listeners = 2, .udp_sockets = 3};
  page_log log;
  {
    fixed_clock clock;
    fixed_buffer_pool<2048, 16> tx, rx;
    const net::stack_config cfg = tables_config();
    std::vector<std::byte> mem(net::stack::tcp_memory_needed(limits, cfg));
    net::protocol_stack<net::stack_protocols{}, logged_pages> st(
        cfg, limits, time::clock_ref(clock), tx, mem, logged_pages{&log});
    CHECK_EQ(log.taken, 1u);
    CHECK_EQ(log.bytes, net::stack::table_bytes<net::stack_protocols{}>(limits));
    CHECK_EQ(log.align, net::stack::table_align);
    CHECK_EQ(log.given, 0u);
    // The stack works in it: 64 connections fill the table and are found again.
    capture_sink out;
    st.attach(&capture_sink::transmit, &out, {});
    auto feed = [&](const std::vector<std::byte>& f) {
      auto frame = rx.try_acquire();
      std::memcpy(frame.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
      st.input(std::move(frame));
    };
    feed(arp_reply_to(cfg.mac, addr(2)));
    auto listener = st.tcp_listen(80);
    for (std::uint16_t i = 0; i < 70; ++i)
      feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(5000 + i), 1000u * i));
    CHECK_EQ(st.connections_in_use(), 64u);
    listener.close();
  }
  CHECK_EQ(log.given, 1u);
  CHECK_EQ(log.given_bytes, log.bytes);
  CHECK_EQ(log.given_align, net::stack::table_align);
  // The run grows with the limits: each connection adds its slot and its index entries.
  CHECK(net::stack::table_bytes<net::stack_protocols{}>({.connections = 64}) >
        net::stack::table_bytes<net::stack_protocols{}>({.connections = 32}));
}

TEST_CASE("netstack: a page source that refuses the tables' run makes the constructor throw "
          "out_of_space") {
  page_log log;
  log.refuse = true;
  const net::stack_limits limits{};
  io::testing::thrown kind = io::testing::thrown::none;
  bool no_space = false;
  try {
    build_logged_ptr(&log, &limits);
  } catch (const vtr::failure& f) {
    kind = io::testing::kind_of(f);
    no_space = f.code() == io::error::no_space;
  }
  CHECK(kind == io::testing::thrown::out_of_space);
  CHECK(no_space);
  CHECK_EQ(log.taken, 0u);
  CHECK_EQ(log.given, 0u); // nothing to give back
  log.refuse = false;
  build_logged_ptr(&log, &limits); // and the same source, giving, builds one
  CHECK_EQ(log.taken, 1u);
  CHECK_EQ(log.given, 1u);
}

TEST_CASE("netstack: a run too large to count saturates, so no page source can give it") {
  // The neighbor count has no bound of its own; its bytes overflow std::size_t.
  net::stack_limits huge;
  huge.ipv6_addresses = 1;
  huge.ipv6_neighbors = std::numeric_limits<std::size_t>::max() / 4;
  std::size_t (*volatile table_bytes)(const net::stack_limits&) =
      &net::stack::table_bytes<net::testing::with_ipv6>;
  CHECK_EQ(table_bytes(huge), std::numeric_limits<std::size_t>::max());
}

TEST_CASE("netstack: limits a stack's protocols cannot use are refused with invalid_argument, "
          "before a run is taken") {
  using io::testing::thrown;
  constexpr net::stack_protocols v4{};
  constexpr net::stack_protocols v6{.ipv6 = true};
  net::stack_limits v6_ok;
  v6_ok.ipv6_addresses = 4;
  auto with = [](net::stack_limits l, auto change) {
    change(l);
    return l;
  };
  bool coded = false;
  CHECK(refusal<v4>(with(net::stack_limits{}, [](auto& l) { l.connections = 0; }), &coded) ==
        thrown::invalid_argument);
  CHECK(coded);
  // Each bound, refused past it and taken at it.
  struct bound {
    void (*past)(net::stack_limits&);
    void (*at)(net::stack_limits&);
    bool ipv6;
  };
  const bound bounds[] = {
      {[](auto& l) { l.connections = 16385; }, [](auto& l) { l.connections = 16384; }, false},
      {[](auto& l) { l.listeners = 0x7fff; }, [](auto& l) { l.listeners = 0x7ffe; }, false},
      {[](auto& l) { l.udp_sockets = 0xffff; }, [](auto& l) { l.udp_sockets = 0xfffe; }, false},
      {[](auto& l) { l.routes = 0x10000; }, [](auto& l) { l.routes = 0xffff; }, false},
      {[](auto& l) { l.reassembly = 0; }, [](auto& l) { l.reassembly = 1; }, false},
      {[](auto& l) { l.ipv6_addresses = 0; }, [](auto& l) { l.ipv6_addresses = 1; }, true},
      {[](auto& l) { l.ipv6_addresses = 17; }, [](auto& l) { l.ipv6_addresses = 16; }, true},
      {[](auto& l) { l.ipv6_neighbors = 0; }, [](auto& l) { l.ipv6_neighbors = 1; }, true},
      {[](auto& l) { l.ipv6_groups = 65; }, [](auto& l) { l.ipv6_groups = 64; }, true},
      {[](auto& l) { l.ipv6_routers = 0; }, [](auto& l) { l.ipv6_routers = 1; }, true},
      {[](auto& l) { l.ipv6_routers = 256; }, [](auto& l) { l.ipv6_routers = 255; }, true},
      {[](auto& l) { l.ipv6_prefixes = 0; }, [](auto& l) { l.ipv6_prefixes = 1; }, true},
      {[](auto& l) { l.ipv6_destinations = 0; }, [](auto& l) { l.ipv6_destinations = 1; }, true},
      {[](auto& l) { l.ipv6_reassembly = 0; }, [](auto& l) { l.ipv6_reassembly = 1; }, true},
  };
  for (const bound& b : bounds) {
    net::stack_limits past = b.ipv6 ? v6_ok : net::stack_limits{};
    net::stack_limits at = past;
    b.past(past);
    b.at(at);
    CHECK((b.ipv6 ? refusal<v6>(past) : refusal<v4>(past)) == thrown::invalid_argument);
    CHECK((b.ipv6 ? refusal<v6>(at) : refusal<v4>(at)) == thrown::none);
  }
  // A count of a protocol not linked is not checked: it is taken as 0.
  CHECK(refusal<net::stack_protocols{.tcp = false}>(
            with(net::stack_limits{}, [](auto& l) { l.connections = 0; })) == thrown::none);
  CHECK(refusal<net::stack_protocols{.reassembly = false}>(
            with(net::stack_limits{}, [](auto& l) { l.reassembly = 0; })) == thrown::none);
  CHECK(refusal<v4>(net::stack_limits{}) == thrown::none); // no IPv6 addresses, no IPv6
  // The constructor refuses before it asks the page source.
  page_log log;
  const net::stack_limits none{.connections = 0};
  thrown kind = thrown::none;
  try {
    build_logged_ptr(&log, &none);
  } catch (const vtr::failure& f) {
    kind = io::testing::kind_of(f);
  }
  CHECK(kind == thrown::invalid_argument);
  CHECK_EQ(log.taken, 0u);
}

TEST_CASE("netstack: limits() is what the stack was built with, a protocol not linked "
          "counting 0") {
  fixed_clock clock;
  fixed_buffer_pool<2048, 4> tx;
  fixed_buffer_pool<2048, 2> reasm;
  const net::stack_config cfg = tables_config();
  const net::stack_limits limits{.connections = 5,
                                 .listeners = 3,
                                 .udp_sockets = 7,
                                 .arp_pending = 9,
                                 .reassembly = 2,
                                 .path_mtus = 6,
                                 .groups = 3,
                                 .routes = 11,
                                 .ipv6_addresses = 3,
                                 .ipv6_neighbors = 5,
                                 .ipv6_groups = 6,
                                 .ipv6_reassembly = 2,
                                 .ipv6_routers = 3,
                                 .ipv6_prefixes = 4,
                                 .ipv6_destinations = 7};
  std::vector<std::byte> mem(net::stack::tcp_memory_needed(limits, cfg));
  {
    net::protocol_stack<net::testing::with_ipv6> st(
        cfg, limits, net::ipv6_config{.stable_secret = random::key{1, 2}, .reassembly = reasm},
        time::clock_ref(clock), tx, mem);
    const net::stack_limits got = st.limits();
    CHECK_EQ(got.connections, 5u);
    CHECK_EQ(got.listeners, 3u);
    CHECK_EQ(got.udp_sockets, 7u);
    CHECK_EQ(got.arp_pending, 9u);
    CHECK_EQ(got.reassembly, 2u);
    CHECK_EQ(got.path_mtus, 6u);
    CHECK_EQ(got.groups, 3u);
    CHECK_EQ(got.routes, 11u);
    CHECK_EQ(got.ipv6_addresses, 3u);
    CHECK_EQ(got.ipv6_neighbors, 5u);
    CHECK_EQ(got.ipv6_groups, 6u);
    CHECK_EQ(got.ipv6_reassembly, 2u);
    CHECK_EQ(got.ipv6_routers, 3u);
    CHECK_EQ(got.ipv6_prefixes, 4u);
    CHECK_EQ(got.ipv6_destinations, 7u);
  }
  net::protocol_stack<net::stack_protocols{.tcp = false, .reassembly = false}> st(
      cfg, limits, time::clock_ref(clock), tx, {});
  const net::stack_limits got = st.limits();
  CHECK_EQ(got.connections, 0u);
  CHECK_EQ(got.reassembly, 0u);
  CHECK_EQ(got.ipv6_addresses, 0u);
  CHECK_EQ(got.ipv6_neighbors, 0u);
  CHECK_EQ(got.udp_sockets, 7u);
  CHECK_EQ(got.routes, 11u);
  // An IPv6 stack without TCP keeps no IPv6 addresses for connections either.
  constexpr net::stack_protocols v6_no_tcp{.tcp = false, .ipv6 = true};
  net::stack_limits more_connections = limits;
  more_connections.connections = 500;
  CHECK_EQ(net::stack::table_bytes<v6_no_tcp>(more_connections),
           net::stack::table_bytes<v6_no_tcp>(limits));
}
