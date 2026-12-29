// What one datagram costs a server that holds many connections: the driver's serve over an
// endpoint with 10 to 50,000 established ones, a socket that hands it datagrams made here
// and drops what it sends, and a clock that this file moves. No network and few bytes: what
// is measured is the way to the connection, its state's cache misses, and what serve does
// for the others meanwhile. The connections are real (their handshake is the test double's);
// their storage is the smallest that shakes hands, some 40 KiB each, so 50,000 take 2 GB.
//
//   made ready   nothing: it is here so that making the connections is in no other row
//   ping         a PING to a connection drawn at random, twice in a row: the second one is
//                acknowledged, so a timer is armed and disarmed and a datagram goes out
//   wake         what an answer finished outside a turn costs: a wait ended by wake()
//   unknown ID   a short header with an invented connection ID (a flood of them)
//   new client   an Initial with an invented ID from an invented address, no slot being
//                free: a Retry
//
// `sealing` is what this file's own work costs in each PING and each unknown ID.
#include <algorithm>
#include <array>
#include <coroutine>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <random>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/quic/testing/packets.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {

void need(bool held, const char* what) {
  if (held)
    return;
  std::fprintf(stderr, "quic_many_bench: %s\n", what);
  std::exit(1);
}

// As a server has them: without these the cipher is most of what is measured.
crypto::cpu_features cpu() noexcept {
#ifdef __x86_64__
  return {.aes = __builtin_cpu_supports("aes") != 0,
          .clmul = __builtin_cpu_supports("pclmul") != 0};
#else
  return {};
#endif
}

struct hand_moved_clock {
  time::instant at{1'000'000'000};
  time::instant now() const noexcept { return at; }
  struct sleep {
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::outcome<void> await_resume() const noexcept { return {}; }
  };
  sleep sleep_until(time::instant, io::cancel_token) noexcept { return {}; }
  // Never fires: the clock is moved only while the driver looks at it itself.
  struct deadline {
    deadline(hand_moved_clock&, io::cancel_source&, time::instant) noexcept {}
    ~deadline() {}
  };
};

enum class kind : std::uint8_t { ping, wake, unknown_id, new_client };

struct world;

// The driver's socket: its receive is answered at once while the benchmark has turns left,
// and waits for the next benchmark run without.
struct made_socket {
  using endpoint_type = io::ipv4_endpoint;
  using received = io::completion<io::datagram_info<endpoint_type>>;
  struct receive_op {
    world* on;
    vtr::lease into;
    bool await_ready() const noexcept;
    void await_suspend(std::coroutine_handle<> h) const noexcept;
    received await_resume() noexcept;
  };
  struct send_op {
    world* on;
    vtr::lease from;
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::completion<std::size_t> await_resume() noexcept;
  };
  world* on;
  receive_op receive_from(vtr::lease into, io::cancel_token) noexcept {
    return {on, std::move(into)};
  }
  send_op send_to(vtr::lease from, endpoint_type, io::cancel_token) noexcept {
    return {on, std::move(from)};
  }
  endpoint_type local_endpoint() const noexcept { return {}; }
};

using small_storage = connection_storage<2, 64, 1024, 8>;

// A connection of the server's and what its client would know.
struct place {
  small_storage memory;
  connection conn{memory.memory()};
  fake_tls tls{fake_tls_options{.side = role::server, .seed = 2}};
  connection_id id;             // one that the client sends to
  io::ipv4_endpoint client;     // where it is
  std::uint64_t next_pn = 1000; // past those of its handshake
};

struct nothing_to_do {
  void operator()(connection&) const noexcept {}
};

struct world {
  explicit world(std::size_t count) {
    const config cfg = settings();
    fake_tls client_tls;
    const auto client_memory = std::make_unique<small_storage>();
    connection client(client_memory->memory());
    places.reserve(count);
    slots.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
      places.push_back(std::make_unique<place>());
      slots.push_back(&places.back()->conn);
      shake_hands(*places.back(), i, client, client_tls, cfg);
    }
    // Every connection's secrets are the same: the doubles' randoms are.
    const auto secret = client_tls.secret(level::application, true);
    need(client_key.install(cipher_suite::aes128_gcm_sha256, secret, cpu()), "the client's key");
    ep.emplace(endpoint_config{.connection = cfg, .tls = {this, &no_session}},
               std::span<connection* const>(slots));
    for (int i = 0; i < 256; ++i)
      make_initial(i, cfg);
    for (const auto& p : places)
      first_ping(*p);
    start_detached(serving.serve(*ep, handler, stop.token()));
  }
  world(const world&) = delete;
  world& operator=(const world&) = delete;
  ~world() {
    stop.request_cancel();
    what = kind::wake;
    if (waiting)
      std::exchange(waiting, {}).resume();
  }

  config settings() {
    config cfg{.entropy = random::entropy_ref(entropy), .static_key = key, .cpu = cpu()};
    cfg.idle_timeout = time::duration::zero();
    cfg.max_streams_bidi = cfg.max_streams_uni = 1;
    return cfg;
  }

  // Through an endpoint of its own, so that making them is not what is measured.
  void shake_hands(place& p, std::size_t number, connection& client, fake_tls& tls,
                   const config& cfg) {
    const auto octet = [number](unsigned shift) {
      return static_cast<std::uint8_t>(number >> shift);
    };
    p.client = io::ipv4_endpoint(io::ipv4_address::from_octets(10, octet(16), octet(8), octet(0)),
                                 static_cast<std::uint16_t>(20000 + number % 40000));
    const path_address from = to_path(p.client), server = to_path(io::ipv4_endpoint{});
    connection* one = &p.conn;
    endpoint door(endpoint_config{.connection = cfg, .tls = {&p.tls, &given_session}},
                  std::span<connection* const>(&one, 1));
    client.reset();
    tls = fake_tls();
    need(client.connect(cfg, tls, server, clock.now()), "connect");
    std::array<std::byte, 1500> d{}, reply{};
    for (int round = 0; round < 50; ++round) {
      bool any = false;
      for (std::size_t n = 0; (n = client.send(d, clock.now()).size) != 0; any = true) {
        // The ID that the client sends to, from its last short header.
        if ((static_cast<std::uint8_t>(d[0]) & 0x80) == 0)
          p.id = connection_id(std::span(d).subspan(1, cfg.local_cid_length));
        (void)door.receive(std::span(d).first(n), from, clock.now(), reply);
      }
      for (std::size_t n = 0; (n = p.conn.send(d, clock.now()).size) != 0; any = true)
        client.receive(std::span(d).first(n), server, 0, clock.now());
      if (any)
        continue;
      const time::instant next = std::min(client.next_timeout(), p.conn.next_timeout());
      if (next == time::instant::max())
        break;
      clock.at = std::max(clock.at, next);
      client.on_timeout(clock.at);
      p.conn.on_timeout(clock.at);
    }
    event e;
    while (p.conn.poll_event(e)) {
    }
    need(p.conn.state() == conn_state::established && !p.id.empty() &&
             p.conn.next_timeout() == time::instant::max(),
         "a connection is not established and quiet");
  }

  // The gap in the packet numbers has the first PING acknowledged at once; from then on it is
  // each second one, and hardly ever one by its timer.
  void first_ping(place& p) {
    static constexpr std::array ping{std::byte{0x01}};
    std::array<std::byte, 1500> d{}, reply{};
    const auto sealed =
        seal_packet(client_key, packet_type::one_rtt, p.id.bytes(), {}, p.next_pn++, ping, 40);
    std::copy(sealed.begin(), sealed.end(), d.begin());
    (void)ep->receive(std::span(d).first(sealed.size()), to_path(p.client), clock.now(), reply);
    need(p.conn.send(d, clock.now()).size != 0, "the first PING was not acknowledged at once");
  }

  void make_initial(int seed, const config& cfg) {
    const auto memory = std::make_unique<small_storage>();
    connection client(memory->memory());
    fake_tls tls(fake_tls_options{.seed = static_cast<std::uint8_t>(seed)});
    std::vector<std::byte> d(1500);
    need(client.connect(cfg, tls, {}, clock.now()), "connect");
    d.resize(client.send(d, clock.now()).size);
    initials.push_back(std::move(d));
  }

  static tls_session* no_session(void*, std::size_t) noexcept { return nullptr; }
  static tls_session* given_session(void* session, std::size_t) noexcept {
    return static_cast<fake_tls*>(session);
  }

  // An address that no connection has.
  io::ipv4_endpoint a_stranger() {
    return {io::ipv4_address{0x80000000u | static_cast<std::uint32_t>(draw())}, 443};
  }

  // The next datagram, into `into`; where it is from.
  io::ipv4_endpoint fill(vtr::lease& into) {
    static constexpr std::array ping{std::byte{0x01}};
    clock.at = clock.at + time::microseconds(1);
    if (what == kind::new_client) {
      put(into, initials[draw() % initials.size()]);
      return a_stranger();
    }
    if (what == kind::unknown_id || (++turn & 1) != 0)
      now_at = places[draw() % places.size()].get();
    connection_id id = now_at->id;
    if (what == kind::unknown_id) {
      const std::uint64_t invented = draw();
      std::memcpy(id.data().data(), &invented, sizeof invented);
    }
    put(into,
        seal_packet(client_key, packet_type::one_rtt, id.bytes(), {}, now_at->next_pn, ping, 40));
    now_at->next_pn += what == kind::ping; // a gap would have the next PING acknowledged at once
    return what == kind::unknown_id ? a_stranger() : now_at->client;
  }
  static void put(vtr::lease& into, std::span<const std::byte> made) {
    std::copy(made.begin(), made.end(), into.spare().begin());
    into.commit(static_cast<std::uint32_t>(made.size()));
  }

  void run(kind of, std::uint64_t count) {
    while (ep->any_ready()) // the turn that serve gives each at its start
      hand_over(kind::unknown_id, 2);
    hand_over(of, count);
  }
  void hand_over(kind of, std::uint64_t count) {
    what = of;
    left = count;
    sent = 0;
    const endpoint_stats before = ep->statistics();
    if (waiting)
      std::exchange(waiting, {}).resume();
    need(left == 0, "the driver stopped");
    const endpoint_stats& after = ep->statistics();
    need(of != kind::ping || (after.routed - before.routed == count && sent == count / 2),
         "a PING found no connection, or was not acknowledged");
    need(of != kind::unknown_id || after.routed == before.routed, "an invented ID was somebody's");
    need(of != kind::new_client || after.retries - before.retries == count, "no Retry");
  }

  hand_moved_clock clock;
  random::seeded_source entropy{7};
  std::mt19937_64 draw{11};
  std::array<std::byte, 32> key{std::byte{5}};
  std::vector<std::unique_ptr<place>> places;
  std::vector<connection*> slots;
  std::vector<std::vector<std::byte>> initials;
  packet_key client_key;
  std::optional<endpoint> ep;

  // What is asked for: `left` more datagrams (or wakes) of this kind.
  kind what = kind::ping;
  std::uint64_t left = 0, turn = 0, sent = 0;
  place* now_at = nullptr;
  std::coroutine_handle<> waiting{};

  fixed_buffer_pool<2048, 8> pool;
  driver_stats stats;
  made_socket socket{this};
  nothing_to_do handler;
  io::cancel_source stop;
  driver<made_socket, hand_moved_clock> serving{socket, clock, pool, stats};
};

bool made_socket::receive_op::await_ready() const noexcept { return on->left != 0; }
void made_socket::receive_op::await_suspend(std::coroutine_handle<> h) const noexcept {
  on->waiting = h;
}
made_socket::received made_socket::receive_op::await_resume() noexcept {
  if (on->left != 0)
    --on->left;
  if (on->what == kind::wake) {
    on->clock.at = on->clock.at + time::microseconds(1);
    on->serving.wake(on->places[on->draw() % on->places.size()]->conn);
    return {std::unexpected(io::error::canceled), std::move(into)};
  }
  const endpoint_type from = on->fill(into);
  const std::size_t size = into.size();
  return {io::datagram_info<endpoint_type>{.size = size, .source = from}, std::move(into)};
}
io::completion<std::size_t> made_socket::send_op::await_resume() noexcept {
  ++on->sent;
  const std::size_t size = from.size();
  return {size, std::move(from)};
}

// One world at a time, the largest needing 2 GB.
world& with(std::size_t connections) {
  static std::unique_ptr<world> made;
  if (made == nullptr || made->places.size() != connections) {
    made.reset();
    made = std::make_unique<world>(connections);
  }
  return *made;
}

// A run of `n` is an even number of datagrams.
template <std::size_t Connections, kind Kind>
void measure(std::uint64_t n) {
  if (bench::smoke()) // these are enough to see that it runs
    with(std::min<std::size_t>(Connections, 20)).run(Kind, 20);
  else
    with(Connections).run(Kind, (n + 1) / 2 * 2);
}
template <std::size_t Connections>
void prepare(std::uint64_t) {
  (void)with(bench::smoke() ? std::min<std::size_t>(Connections, 20) : Connections);
}

} // namespace

BENCHMARK("quic: sealing a PING (this file's own work)", n) {
  packet_key k;
  const std::array<std::byte, 32> secret{std::byte{1}};
  need(k.install(cipher_suite::aes128_gcm_sha256, std::span(secret).first(32), cpu()), "a key");
  const std::array<std::byte, 8> id{};
  const std::array ping{std::byte{0x01}};
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(seal_packet(k, packet_type::one_rtt, id, {}, i, ping, 40).data());
}

#define WITH(count, text)                                                                          \
  static const bench::registrar rows_##count[] = {                                                 \
      {"quic: " text " connections, made ready", &prepare<count>},                                 \
      {"quic: " text " connections, ping", &measure<count, kind::ping>},                           \
      {"quic: " text " connections, wake", &measure<count, kind::wake>},                           \
      {"quic: " text " connections, unknown ID", &measure<count, kind::unknown_id>},               \
      {"quic: " text " connections, new client", &measure<count, kind::new_client>}};
WITH(10, "10")
WITH(100, "100")
WITH(1000, "1,000")
WITH(10000, "10,000")
WITH(50000, "50,000")

VTR_BENCH_MAIN
