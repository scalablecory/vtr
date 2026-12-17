// netstack_ipv4_test: the stack's tables (decision 0113 item 15): run-time limits checked
// against the protocols linked, one run from the page source taken at construction and
// given back at destruction, a refused run thrown as out_of_space; the connection slots in
// chunks from the same source, grown, given back with a spare and refused as a full table,
// through the stack and through slot_chunks alone (see ipv4_test.hpp).
#include "ipv4_test.hpp"

#include <limits>
#include <new>
#include <optional>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/detail/slot_chunks_impl.hpp>

namespace {

// What a logged_pages source was asked for and gave back: the table run first, then the
// connection chunks.
struct page_log {
  std::size_t taken = 0, given = 0;             // runs
  std::size_t bytes = 0, align = 0;             // the last run taken
  std::size_t given_bytes = 0, given_align = 0; // the last run given back
  std::size_t refused = 0;                      // requests refused
  std::size_t taken_bytes = 0;                  // every run taken, summed
  bool refuse = false;
};
// A page source over the system pages that records its calls in a log, or refuses.
struct logged_pages {
  page_log* log = nullptr;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (log->refuse) {
      ++log->refused;
      return nullptr;
    }
    ++log->taken;
    log->taken_bytes += bytes;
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
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  net::protocol_stack<net::stack_protocols{}, logged_pages> st(
      cfg, *limits, time::clock_ref(clock), tx, {tcp_rx, tcp_tx}, logged_pages{log});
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

// A logged stack with a listener on port 80, fed frames from a raw peer (addr(99)).
struct logged_stack {
  page_log log;
  fixed_clock clock;
  fixed_buffer_pool<2048, 16> tx, rx;
  net::stack_config cfg = tables_config();
  paged_buffer_pool<> tcp_rx{cfg.tcp_rx_buffer}, tcp_tx{cfg.tcp_tx_buffer};
  capture_sink out;
  std::optional<net::protocol_stack<net::stack_protocols{}, logged_pages>> st;
  std::optional<net::tcp_listener> listener;

  explicit logged_stack(const net::stack_limits& limits, bool syn_cookies = true) {
    cfg.syn_cookies = syn_cookies;
    st.emplace(cfg, limits, time::clock_ref(clock), tx, net::tcp_pools(tcp_rx, tcp_tx),
               logged_pages{&log});
    st->attach(&capture_sink::transmit, &out, {});
    feed(arp_reply_to(cfg.mac, addr(2)));
    listener.emplace(st->tcp_listen(80));
  }
  ~logged_stack() {
    listener.reset();
    st.reset();
  }
  void feed(const std::vector<std::byte>& f) {
    auto frame = rx.try_acquire();
    std::memcpy(frame.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st->input(std::move(frame));
  }
  // A SYN from port 5000 + i, leaving a half-open connection; its reset ends it.
  void syn(std::uint16_t i) {
    feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(5000 + i), 1000u * i));
  }
  void reset(std::uint16_t i) {
    feed(tcp_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(5000 + i), 1000u * i + 1, 0,
                   tcp::flag::rst));
  }
};

TEST_CASE("netstack: a stack's tables are one run from its page source, given back when it "
          "is destroyed") {
  const net::stack_limits limits{.connections = 64, .listeners = 2, .udp_sockets = 3};
  page_log log;
  {
    fixed_clock clock;
    fixed_buffer_pool<2048, 16> tx, rx;
    const net::stack_config cfg = tables_config();
    paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
    net::protocol_stack<net::stack_protocols{}, logged_pages> st(
        cfg, limits, time::clock_ref(clock), tx, {tcp_rx, tcp_tx}, logged_pages{&log});
    CHECK_EQ(log.taken, 1u); // the run, and no connection chunk yet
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
    CHECK_EQ(log.taken, 3u); // the run and two chunks of 32 slots
    CHECK_EQ(log.align, net::stack::table_align);
    listener.close();
  }
  CHECK_EQ(log.given, 3u); // the chunks, then the run
  CHECK_EQ(log.given_bytes, net::stack::table_bytes<net::stack_protocols{}>(limits));
  CHECK_EQ(log.given_align, net::stack::table_align);
  // The run grows with the limits: each connection adds its index, heap and generation
  // entries, a bit and a share of a directory entry (the slots are in the chunks).
  CHECK(net::stack::table_bytes<net::stack_protocols{}>({.connections = 64}) >
        net::stack::table_bytes<net::stack_protocols{}>({.connections = 32}));
  CHECK(net::stack::table_bytes<net::stack_protocols{}>({.connections = 1001}) -
            net::stack::table_bytes<net::stack_protocols{}>({.connections = 1}) <
        1000u * 32);
}

TEST_CASE("netstack: connection slots grow past the first chunk and the chunks a burst left "
          "free go back at the next poll, one kept as a spare") {
  logged_stack s({.connections = 100});
  REQUIRE(s.log.taken == 1u); // the run alone: an idle stack holds no chunk
  for (std::uint16_t i = 0; i < 32; ++i)
    s.syn(i);
  CHECK_EQ(s.st->connections_in_use(), 32u);
  CHECK_EQ(s.log.taken, 2u); // the first chunk holds 32
  const std::size_t chunk = s.log.bytes;
  s.syn(32);
  CHECK_EQ(s.st->connections_in_use(), 33u);
  CHECK_EQ(s.log.taken, 3u); // the 33rd slot is in a second chunk
  CHECK_EQ(s.log.bytes, chunk);
  for (std::uint16_t i = 33; i < 70; ++i)
    s.syn(i);
  CHECK_EQ(s.st->connections_in_use(), 70u);
  CHECK_EQ(s.log.taken, 4u);
  for (std::uint16_t i = 0; i < 70; ++i)
    s.reset(i);
  CHECK_EQ(s.st->connections_in_use(), 0u);
  CHECK_EQ(s.log.given, 0u); // nothing goes back inside a release
  s.st->poll();
  CHECK_EQ(s.log.given, 2u); // two of the three free chunks
  CHECK_EQ(s.log.given_bytes, chunk);
  s.st->poll();
  CHECK_EQ(s.log.given, 2u); // the spare stays
  s.syn(0);                  // and serves the next connection
  CHECK_EQ(s.st->connections_in_use(), 1u);
  CHECK_EQ(s.log.taken, 4u);
  s.syn(1);
  s.syn(40); // chunks given back are taken again as the table grows
  for (std::uint16_t i = 2; i < 34; ++i)
    s.syn(static_cast<std::uint16_t>(100 + i));
  CHECK_EQ(s.st->connections_in_use(), 35u);
  CHECK_EQ(s.log.taken, 5u);
}

TEST_CASE("netstack: bytes_at_limit is the tables' run and every connection chunk a full table "
          "holds, each as the page source holds it") {
  const net::stack_limits limits{.connections = 70};
  logged_stack s(limits);
  for (std::uint16_t i = 0; i < 80; ++i)
    s.syn(i);
  REQUIRE(s.st->connections_in_use() == 70u);
  REQUIRE(s.log.taken == 4u); // the run and three chunks, the last partly past the limit
  constexpr net::stack_protocols v4{};
  CHECK_EQ(net::stack::bytes_at_limit<v4>(limits), s.log.taken_bytes);
  const std::size_t chunk = s.log.bytes;
  // Each run as a page source that rounds to 4 KiB pages holds it.
  std::size_t (*pages)(std::size_t) = [](std::size_t bytes) -> std::size_t {
    return (bytes + 4095) / 4096 * 4096;
  };
  CHECK_EQ(net::stack::bytes_at_limit<v4>(limits, pages),
           pages(net::stack::table_bytes<v4>(limits)) + 3 * pages(chunk));
  // A limit under a chunk's slots: one chunk of that many.
  const net::stack_limits few{.connections = 5};
  logged_stack small(few);
  for (std::uint16_t i = 0; i < 5; ++i)
    small.syn(i);
  REQUIRE(small.log.taken == 2u);
  CHECK_EQ(net::stack::bytes_at_limit<v4>(few), small.log.taken_bytes);
  // An IPv6 stack's slots each hold their IPv6 addresses after the chunk's slots.
  constexpr net::stack_protocols v6 = net::testing::with_ipv6;
  const net::stack_limits dual{.connections = 70, .ipv6_addresses = 2};
  CHECK_EQ(net::stack::bytes_at_limit<v6>(dual) - net::stack::table_bytes<v6>(dual),
           3 * 32 * sizeof(net::v6::conn_addrs) + 3 * chunk);
  // Without TCP, the run alone.
  constexpr net::stack_protocols udp_only{.tcp = false};
  const net::stack_limits no_tcp{.connections = 0};
  CHECK_EQ(net::stack::bytes_at_limit<udp_only>(no_tcp), net::stack::table_bytes<udp_only>(no_tcp));
}

TEST_CASE("netstack: a connection chunk the page source refuses is a full table: a SYN gets a "
          "cookie or is dropped, an open no_buffer_space, a full chunk evicts") {
  {
    logged_stack s({.connections = 100});
    s.log.refuse = true;
    s.syn(0);
    CHECK_EQ(s.st->connections_in_use(), 0u);
    CHECK_EQ(s.st->stats().tcp_syn_cookies_sent, 1u);
    auto open = s.st->tcp_connect({addr(99), 80});
    REQUIRE(open.await_ready());
    const auto opened = open.await_resume();
    REQUIRE(!opened);
    CHECK(opened.error() == io::error::no_buffer_space);
    CHECK_EQ(s.log.refused, 2u);
    s.log.refuse = false; // the same table grows once the source gives
    s.syn(1);
    CHECK_EQ(s.st->connections_in_use(), 1u);
  }
  {
    logged_stack s({.connections = 100}, /*syn_cookies=*/false);
    s.log.refuse = true;
    s.syn(0);
    CHECK_EQ(s.st->connections_in_use(), 0u);
    CHECK_EQ(s.st->stats().tcp_syn_dropped, 1u);
    s.log.refuse = false;
    for (std::uint16_t i = 1; i <= 32; ++i)
      s.syn(i);
    REQUIRE(s.st->connections_in_use() == 32u);
    // A full chunk and a refused one: the oldest half-open connection gives up its slot.
    s.log.refuse = true;
    s.syn(33);
    CHECK_EQ(s.st->connections_in_use(), 32u);
    CHECK_EQ(s.st->stats().tcp_syn_evicted, 1u);
  }
}

namespace vtr::net::testing {
// The stack's private state these tests read (stack.hpp befriends it).
struct stack_access {
  // The handle a stream on connection slot `slot` would hold now.
  static detail::handle_id handle(const stack& s, std::uint32_t slot) {
    return {slot, s.conns_.generation(slot)};
  }
  // Whether the stack resolves `id` to a connection, as a stream's every call does.
  static bool resolves(stack& s, detail::handle_id id) { return s.conn(id) != nullptr; }
};
} // namespace vtr::net::testing

TEST_CASE("netstack: a stale connection handle resolves to nothing, whether its slot was taken "
          "again or its chunk went back") {
  using access = net::testing::stack_access;
  logged_stack s({.connections = 64});
  s.syn(0);
  REQUIRE(s.st->connections_in_use() == 1u);
  const net::detail::handle_id first = access::handle(*s.st, 0);
  CHECK(access::resolves(*s.st, first));
  s.reset(0);
  s.syn(1); // takes slot 0 again, in a new generation
  REQUIRE(s.st->connections_in_use() == 1u);
  CHECK(!access::resolves(*s.st, first));
  CHECK(access::resolves(*s.st, access::handle(*s.st, 0)));
  // Slot 32 is in the second chunk, which goes back at the poll after its last release.
  for (std::uint16_t i = 2; i <= 33; ++i)
    s.syn(i);
  REQUIRE(s.st->connections_in_use() == 33u);
  REQUIRE(s.log.taken == 3u);
  const net::detail::handle_id in_second = access::handle(*s.st, 32);
  CHECK(access::resolves(*s.st, in_second));
  for (std::uint16_t i = 1; i <= 33; ++i)
    s.reset(i);
  s.st->poll();
  REQUIRE(s.log.given == 1u);
  CHECK(!access::resolves(*s.st, in_second)); // its chunk is gone
  for (std::uint16_t i = 40; i < 73; ++i)
    s.syn(i);
  REQUIRE(s.st->connections_in_use() == 33u);
  REQUIRE(s.log.taken == 4u);                 // the second chunk taken again
  CHECK(!access::resolves(*s.st, in_second)); // its slot is in use, in a later generation
  CHECK(access::resolves(*s.st, access::handle(*s.st, 32)));
}

namespace {
// Runs a guarded_pages source gave, and those given back with a guard byte changed.
struct guard_log {
  std::size_t runs = 0, damaged = 0;
  std::vector<std::pair<const std::byte*, std::size_t>> live; // each held run and its bytes
};
constexpr std::size_t guard_bytes = 4096; // a multiple of every alignment the stack asks
constexpr std::byte guard_fill{0xa5};

// Whether the guards around the run at `run` of `bytes` are as filled.
bool guards_intact(const std::byte* run, std::size_t bytes) {
  for (std::size_t i = 0; i < guard_bytes; ++i)
    if (run[-1 - static_cast<std::ptrdiff_t>(i)] != guard_fill || run[bytes + i] != guard_fill)
      return false;
  return true;
}

// A page source over the system pages that puts filled guard bytes before and after each run
// it gives, so a write outside the run shows when the guards are read.
struct guarded_pages {
  guard_log* log = nullptr;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    VTR_ASSERT(align <= guard_bytes);
    auto* block = static_cast<std::byte*>(alloc::pages::allocate(bytes + 2 * guard_bytes, align));
    if (block == nullptr)
      return nullptr;
    std::memset(block, std::to_integer<int>(guard_fill), guard_bytes);
    std::memset(block + guard_bytes + bytes, std::to_integer<int>(guard_fill), guard_bytes);
    ++log->runs;
    log->live.emplace_back(block + guard_bytes, bytes);
    return block + guard_bytes;
  }
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    const auto* at = static_cast<const std::byte*>(run);
    if (!guards_intact(at, bytes))
      ++log->damaged;
    std::erase(log->live, std::pair<const std::byte*, std::size_t>(at, bytes));
    alloc::pages::deallocate(static_cast<std::byte*>(run) - guard_bytes, bytes + 2 * guard_bytes,
                             align);
  }
};
static_assert(alloc::allocator<guarded_pages>);

// Every count nonzero, so every table of every protocol is in the run.
constexpr net::stack_limits every_table{.connections = 40,
                                        .listeners = 2,
                                        .udp_sockets = 3,
                                        .arp_pending = 2,
                                        .reassembly = 2,
                                        .path_mtus = 2,
                                        .groups = 2,
                                        .routes = 2,
                                        .ipv6_addresses = 2,
                                        .ipv6_neighbors = 2,
                                        .ipv6_groups = 2,
                                        .ipv6_reassembly = 2,
                                        .ipv6_routers = 2,
                                        .ipv6_prefixes = 2,
                                        .ipv6_destinations = 2};

// Builds a stack linking `P` over a guarded source, fills two connection chunks and uses a
// table of each other kind, and destroys it; the log says what the guards saw.
template <net::stack_protocols P>
void use_guarded(guard_log& log) {
  fixed_clock clock;
  fixed_buffer_pool<2048, 16> tx, rx, reassembly;
  const net::stack_config cfg = tables_config();
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  std::optional<net::protocol_stack<P, guarded_pages>> st;
  if constexpr (P.ipv6)
    st.emplace(cfg, every_table,
               net::ipv6_config{.stable_secret = {3, 4}, .reassembly = reassembly},
               time::clock_ref(clock), tx, net::tcp_pools(tcp_rx, tcp_tx), guarded_pages{&log});
  else
    st.emplace(cfg, every_table, time::clock_ref(clock), tx, net::tcp_pools(tcp_rx, tcp_tx),
               guarded_pages{&log});
  capture_sink out;
  st->attach(&capture_sink::transmit, &out, {});
  const auto feed = [&](const std::vector<std::byte>& f) {
    auto frame = rx.try_acquire();
    std::memcpy(frame.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st->input(std::move(frame));
  };
  feed(arp_reply_to(cfg.mac, addr(2)));
  auto listener = st->tcp_listen(80);
  for (std::uint16_t i = 0; i < 40; ++i)
    feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(5000 + i), 1000u * i));
  REQUIRE(st->connections_in_use() == 40u);
  auto socket = st->udp_bind(53);
  REQUIRE(st->join_group(io::ipv4_address::from_octets(224, 0, 0, 251)));
  const ip::route route{.destination = addr(0), .prefix_length = 16, .router = addr(1)};
  REQUIRE(st->set_routes(std::span(&route, 1)) == 1u);
  st->poll();
  REQUIRE(log.live.size() == 3u); // the run and two chunks
  for (const auto& [run, bytes] : log.live)
    CHECK(guards_intact(run, bytes));
  socket.close();
  listener.close();
  st.reset();
}
} // namespace

TEST_CASE("netstack: every table lies inside the run the stack took, and every connection "
          "slot inside its chunk's run") {
  guard_log v4, v6;
  use_guarded<net::stack_protocols{}>(v4);
  CHECK_EQ(v4.runs, 3u);
  CHECK_EQ(v4.damaged, 0u);
  CHECK(v4.live.empty());
  use_guarded<net::testing::with_ipv6>(v6);
  CHECK_EQ(v6.runs, 3u);
  CHECK_EQ(v6.damaged, 0u);
  CHECK(v6.live.empty());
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
      {[](auto& l) { l.connections = 0x80000000; }, [](auto& l) { l.connections = 0x7fffffff; },
       false},
      {[](auto& l) { l.listeners = 0x80000000; }, [](auto& l) { l.listeners = 0x7fffffff; }, false},
      {[](auto& l) { l.udp_sockets = 0xffffffff; }, [](auto& l) { l.udp_sockets = 0xfffffffe; },
       false},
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
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  {
    net::protocol_stack<net::testing::with_ipv6> st(
        cfg, limits, net::ipv6_config{.stable_secret = random::key{1, 2}, .reassembly = reasm},
        time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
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

// --- slot_chunks alone -------------------------------------------------------------------------

namespace {

// A slot that counts the live ones, so a chunk's slots are seen built and destroyed.
struct counted_slot {
  static inline int live = 0;
  int value = 7;
  counted_slot() noexcept { ++live; }
  counted_slot(const counted_slot&) = delete;
  ~counted_slot() { --live; }
};

struct chunk_log {
  std::size_t taken = 0, given = 0, refused = 0;
  std::size_t bytes = 0, given_bytes = 0;
  bool refuse = false;
};
void* take_chunk(void* ctx, std::size_t bytes) noexcept {
  auto* log = static_cast<chunk_log*>(ctx);
  if (log->refuse) {
    ++log->refused;
    return nullptr;
  }
  ++log->taken;
  log->bytes = bytes;
  return ::operator new(bytes, std::align_val_t{64});
}
void give_chunk(void* ctx, void* chunk, std::size_t bytes) noexcept {
  auto* log = static_cast<chunk_log*>(ctx);
  ++log->given;
  log->given_bytes = bytes;
  ::operator delete(chunk, std::align_val_t{64});
}

// slot_chunks over arrays of its own, `limit` slots of `extra` bytes each besides.
struct chunk_table {
  using table = net::detail::slot_chunks<counted_slot>;
  chunk_log log;
  std::vector<net::detail::slot_chunk<counted_slot>> directory;
  std::vector<std::uint64_t> bits;
  std::vector<std::uint16_t> generations;
  table slots;
  explicit chunk_table(std::uint32_t limit, std::size_t extra = 0)
      : directory(table::directory_size(limit)), bits(table::bitmap_words(limit)),
        generations(limit),
        slots(directory, bits, generations, extra, {&log, &take_chunk, &give_chunk}) {}
  chunk_table(const chunk_table&) = delete;
  ~chunk_table() { slots.give_back_all(); }
  // `count` slots taken; false if one was refused or out of order.
  bool take(std::uint32_t first, std::uint32_t count) {
    for (std::uint32_t i = first; i < first + count; ++i)
      if (slots.acquire() != std::optional<std::uint32_t>(i))
        return false;
    return true;
  }
  void release(std::uint32_t first, std::uint32_t count) {
    for (std::uint32_t i = first; i < first + count; ++i)
      slots.release(i);
  }
  [[nodiscard]] std::size_t walked() const {
    std::size_t n = 0;
    for (const counted_slot& s : slots)
      n += s.value == 7 ? 1 : 0;
    return n;
  }
};

} // namespace

TEST_CASE("netstack: slot chunks give the lowest free slot of a held chunk, and take a chunk "
          "only when the held ones are full") {
  {
    chunk_table t(100);
    CHECK_EQ(t.slots.chunks_held(), 0u);
    CHECK(t.take(0, 32));
    CHECK_EQ(t.log.taken, 1u);
    CHECK_EQ(t.log.bytes, 32 * sizeof(counted_slot));
    CHECK_EQ(counted_slot::live, 32);
    t.slots.release(5);
    t.slots.release(9);
    CHECK(t.slots.acquire() == std::optional<std::uint32_t>(5));
    CHECK(t.slots.acquire() == std::optional<std::uint32_t>(9));
    CHECK_EQ(t.log.taken, 1u);
    CHECK(t.take(32, 1)); // the held chunk is full: the next one
    CHECK_EQ(t.log.taken, 2u);
    CHECK_EQ(t.slots.chunks_held(), 2u);
    CHECK_EQ(counted_slot::live, 64);
    CHECK_EQ(t.walked(), 64u); // the walk covers the held chunks' slots
    // Past the first bitmap word, a slot released below it is still the lowest free one.
    CHECK(t.take(33, 32));
    CHECK_EQ(t.slots.chunks_held(), 3u);
    t.slots.release(5);
    CHECK(t.slots.acquire() == std::optional<std::uint32_t>(5));
  }
  CHECK_EQ(counted_slot::live, 0);
}

TEST_CASE("netstack: slot chunks hold no slot past the limit, in a last chunk partly past it "
          "or a chunk smaller than 32") {
  {
    chunk_table t(40);
    CHECK(t.take(0, 40));
    CHECK(!t.slots.acquire());
    CHECK_EQ(t.log.taken, 2u);
    t.slots.release(39);
    CHECK(t.slots.acquire() == std::optional<std::uint32_t>(39));
    CHECK(t.slots.find(40) == nullptr);
    CHECK(t.slots.find(39) != nullptr);
  }
  {
    chunk_table t(5, 4);
    CHECK_EQ(t.slots.chunk_bytes(), 5 * (sizeof(counted_slot) + 4));
    CHECK(t.take(0, 5));
    CHECK(!t.slots.acquire());
    CHECK_EQ(t.log.taken, 1u);
    CHECK_EQ(t.log.bytes, 5 * (sizeof(counted_slot) + 4));
  }
  CHECK_EQ(counted_slot::live, 0);
}

TEST_CASE("netstack: a slot chunk the source refuses leaves the table full until it gives, "
          "free slots of held chunks still served") {
  chunk_table t(64);
  t.log.refuse = true;
  CHECK(!t.slots.acquire());
  CHECK_EQ(t.log.refused, 1u);
  CHECK_EQ(t.slots.chunks_held(), 0u);
  t.log.refuse = false;
  CHECK(t.take(0, 32));
  t.log.refuse = true;
  CHECK(!t.slots.acquire());
  CHECK_EQ(t.log.refused, 2u);
  t.slots.release(3);
  CHECK(t.slots.acquire() == std::optional<std::uint32_t>(3)); // asking the source nothing
  CHECK_EQ(t.log.refused, 2u);
  t.log.refuse = false;
  CHECK(t.take(32, 1));
}

TEST_CASE("netstack: a release that frees a second slot chunk gives nothing back until trim, "
          "which keeps the lowest free chunk as the spare") {
  chunk_table t(128);
  REQUIRE(t.take(0, 96));
  t.release(32, 32); // the first wholly free chunk: the spare
  CHECK(!t.slots.trim_due());
  t.release(64, 32);
  CHECK(t.slots.trim_due());
  CHECK_EQ(t.log.given, 0u);
  CHECK(t.slots.find(64) != nullptr); // still there for a caller walking the slots
  t.slots.trim();
  CHECK(!t.slots.trim_due());
  CHECK_EQ(t.log.given, 1u);
  CHECK_EQ(t.log.given_bytes, 32 * sizeof(counted_slot));
  CHECK(t.slots.find(64) == nullptr);
  CHECK(t.slots.find(32) != nullptr);
  t.release(0, 32); // a lower chunk empties: it becomes the spare, the higher goes
  t.slots.trim();
  CHECK_EQ(t.log.given, 2u);
  CHECK(t.slots.find(32) == nullptr);
  CHECK(t.slots.find(0) != nullptr);
  CHECK_EQ(t.slots.chunks_held(), 1u);
  CHECK_EQ(counted_slot::live, 32);
  CHECK(t.take(0, 1)); // from the spare
  CHECK_EQ(t.log.taken, 3u);
  t.slots.trim(); // nothing due
  CHECK_EQ(t.log.given, 2u);
}

TEST_CASE("netstack: slot generations outlive the chunks, so a slot taken again after its "
          "chunk came back never matches an old handle") {
  chunk_table t(64);
  REQUIRE(t.take(0, 33));
  const std::uint16_t first = t.slots.generation(32);
  t.release(0, 33);
  t.slots.trim();
  REQUIRE(t.slots.find(32) == nullptr); // its chunk went back
  CHECK_EQ(t.slots.generation(32), first);
  REQUIRE(t.take(0, 33));
  CHECK(t.slots.find(32) != nullptr);
  CHECK_EQ(t.slots.generation(32), static_cast<std::uint16_t>(first + 1));
  CHECK_EQ(t.slots.generation(31), static_cast<std::uint16_t>(2));
}

TEST_CASE("netstack: a slot's extra bytes follow its chunk's slots, one run a chunk") {
  chunk_table t(64, 12);
  CHECK_EQ(t.slots.chunk_bytes(), 32 * (sizeof(counted_slot) + 12));
  REQUIRE(t.take(0, 33));
  auto* first = reinterpret_cast<std::byte*>(&t.slots[0]);
  CHECK(t.slots.extra(0) == first + 32 * sizeof(counted_slot));
  CHECK(t.slots.extra(31) == first + 32 * sizeof(counted_slot) + 31 * 12);
  auto* second = reinterpret_cast<std::byte*>(&t.slots[32]);
  CHECK(t.slots.extra(32) == second + 32 * sizeof(counted_slot));
  CHECK(&t.slots[33] == &t.slots[32] + 1);
  t.slots.give_back_all();
  CHECK_EQ(t.log.given, t.log.taken);
  CHECK_EQ(counted_slot::live, 0);
  CHECK_EQ(t.walked(), 0u);
}

TEST_CASE("netstack: slot chunks over hundreds of chunks take, count and trim through their "
          "bitmaps' summary levels") {
  // 5,000 slots: 157 chunks, so the chunk bitmaps have three words and a summary above.
  chunk_table t(5000);
  REQUIRE(t.take(0, 3000)); // 94 chunks, the last partly taken
  CHECK_EQ(t.slots.taken(), 3000u);
  CHECK_EQ(t.slots.chunks_held(), 94u);
  t.release(1, 2998); // every chunk but the first and the last wholly free except slot 0, 2999
  CHECK_EQ(t.slots.taken(), 2u);
  CHECK(t.slots.trim_due());
  t.slots.trim(); // chunk 1 stays as the spare; chunks 2 to 92 go back
  CHECK_EQ(t.log.given, 91u);
  CHECK_EQ(t.slots.chunks_held(), 3u);
  CHECK(t.slots.find(32) != nullptr);
  CHECK(t.slots.find(64) == nullptr);
  CHECK(t.slots.find(2944) == nullptr);
  CHECK(t.slots.find(2999) != nullptr);
  // Taking again fills the held chunks lowest first (chunk 0, the spare, the last's free
  // slots), and only then takes the lowest chunk not held.
  CHECK(t.take(1, 31));
  CHECK(t.take(32, 32));
  CHECK(t.take(2976, 23));
  CHECK(t.take(3000, 8));
  CHECK_EQ(t.log.taken, 94u);
  CHECK(t.take(64, 1));
  CHECK_EQ(t.log.taken, 95u);
  CHECK_EQ(t.slots.taken(), 97u);
}

// --- bit_tree alone ----------------------------------------------------------------------------

TEST_CASE("netstack: a bit tree finds the lowest and the next clear bit through its summary "
          "levels, and never a bit past its size") {
  for (const std::size_t size : {std::size_t{1}, std::size_t{64}, std::size_t{65},
                                 std::size_t{4096}, std::size_t{4097}, std::size_t{300'001}}) {
    std::vector<std::uint64_t> words(net::detail::bit_tree::words_for(size));
    net::detail::bit_tree tree(words, size, true);
    CHECK_EQ(tree.size(), size);
    CHECK_EQ(tree.lowest_clear(), 0u);
    CHECK_EQ(tree.next_clear(size - 1), size - 1);
    CHECK_EQ(tree.next_clear(size), net::detail::bit_tree::none);
    for (std::size_t i = 0; i < size; ++i)
      tree.set(i);
    CHECK_EQ(tree.lowest_clear(), net::detail::bit_tree::none); // the padding stays set
    const std::size_t middle = size / 2;
    tree.clear(size - 1);
    CHECK_EQ(tree.lowest_clear(), size - 1);
    tree.clear(middle);
    CHECK_EQ(tree.lowest_clear(), middle);
    CHECK_EQ(tree.next_clear(middle + 1),
             middle + 1 < size ? size - 1 : net::detail::bit_tree::none);
    tree.set(middle);
    tree.set(size - 1);
    CHECK_EQ(tree.lowest_clear(), net::detail::bit_tree::none);
    CHECK(tree.test(middle));
  }
}

TEST_CASE("netstack: a bit tree made full finds nothing until a bit is cleared") {
  std::vector<std::uint64_t> words(net::detail::bit_tree::words_for(70'000));
  net::detail::bit_tree tree(words, 70'000);
  CHECK_EQ(tree.lowest_clear(), net::detail::bit_tree::none);
  tree.clear_bits(1000, 0xf0);
  CHECK_EQ(tree.lowest_clear(), 64'004u);
  CHECK_EQ(tree.next_clear(64'006), 64'006u);
  CHECK_EQ(tree.next_clear(64'008), net::detail::bit_tree::none);
  tree.set_bits(1000, 0x30);
  CHECK_EQ(tree.lowest_clear(), 64'006u);
}

TEST_CASE("netstack: a port index finds each port's entries through inserts and removals in "
          "any order, at half its buckets") {
  using net::detail::port_entry;
  using net::detail::port_index;
  using net::detail::port_kind;
  CHECK_EQ(port_index::buckets_for(0), 0u);
  CHECK_EQ(port_index::buckets_for(3), 8u);
  CHECK_EQ(port_index::buckets_for(4), 8u);
  CHECK_EQ(port_index::buckets_for(std::numeric_limits<std::size_t>::max() / 2),
           std::numeric_limits<std::size_t>::max());
  CHECK(!port_index{}.bound(80)); // none: no buckets
  // Six entries in 16 buckets over eight ports whose home buckets are the last two and the
  // first (each found by inserting it alone), so clusters form, cross the end and hold
  // several entries of a port; the model is a list of (port, kind, slot).
  struct entry {
    std::uint16_t port;
    port_kind kind;
    std::uint32_t slot;
  };
  constexpr std::size_t entries = 6;
  std::vector<port_entry> buckets(port_index::buckets_for(entries));
  REQUIRE(buckets.size() == 16u);
  port_index index(buckets);
  std::vector<std::uint16_t> ports;
  std::size_t at_home[16] = {};
  for (std::uint16_t p = 8000; ports.size() < 8 && p < 60000; ++p) {
    index.insert(p, port_kind::udp, 0);
    std::size_t home = 0;
    while (buckets[home].slot == port_entry::empty)
      ++home;
    index.erase(p, port_kind::udp, 0);
    const std::size_t wanted = home == 15 || home == 0 ? 3 : home == 14 ? 2 : 0;
    if (at_home[home] < wanted) {
      ++at_home[home];
      ports.push_back(p);
    }
  }
  REQUIRE(ports.size() == 8u);
  std::vector<entry> model;
  random::generator rng(random::key{11, 12});
  // Slot numbers counted per kind, so a socket and a listener share each number.
  std::uint32_t next_slot[2] = {0, 0};
  std::size_t checked = 0, mismatches = 0;
  for (int step = 0; step < 4000; ++step) {
    if (model.size() < entries && (model.empty() || rng.below(2) == 0)) {
      const std::uint32_t kind = rng.below(2);
      const entry e{ports[rng.below(8)], kind == 0 ? port_kind::udp : port_kind::listener,
                    next_slot[kind]++};
      index.insert(e.port, e.kind, e.slot);
      model.push_back(e);
    } else {
      const std::size_t at = rng.below(static_cast<std::uint32_t>(model.size()));
      index.erase(model[at].port, model[at].kind, model[at].slot);
      model.erase(model.begin() + static_cast<std::ptrdiff_t>(at));
    }
    // Every port's entries, and only those, are found.
    for (const std::uint16_t port : ports) {
      std::size_t want = 0, found = 0;
      for (const entry& e : model)
        want += e.port == port ? 1 : 0;
      index.find(port, [&](port_kind kind, std::uint32_t slot) noexcept {
        for (const entry& e : model)
          found += e.port == port && e.kind == kind && e.slot == slot ? 1 : 0;
        return false;
      });
      mismatches += found != want || index.bound(port) != (want > 0) ? 1 : 0;
      ++checked;
    }
  }
  CHECK_EQ(checked, 32'000u);
  CHECK_EQ(mismatches, 0u);
  // Emptied, every bucket is empty again.
  for (const entry& e : model)
    index.erase(e.port, e.kind, e.slot);
  std::size_t left = 0;
  for (const port_entry& b : buckets)
    left += b.slot != port_entry::empty ? 1 : 0;
  CHECK_EQ(left, 0u);
}
