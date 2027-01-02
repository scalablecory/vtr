// A client and a server connection (behind an endpoint) joined by an in-memory link with
// latency, loss, duplication, reordering and corruption from a fixed seed, on a virtual
// clock. Each step sends what both sides have, delivers what is due, fires timers, and
// otherwise jumps to the next event. Tests can watch or rewrite every datagram. For the
// tests of quic and of the protocols over it (http3); hosted only.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <random>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/quic/testing/pooled_storage.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::quic::testing {

// Rings for the default config's 8 + 4 peer streams and a few of our own. With
// VTR_QUIC_TEST_ON_DEMAND the same with memory on demand: quic's tests run in both.
#ifdef VTR_QUIC_TEST_ON_DEMAND
using storage = pooled_connection_storage<8192, 4096>;
#else
using storage = connection_storage<16, 8192, 4096>;
#endif

// The IPv4 address 10.0.0.`host` with `port`.
inline path_address addr(std::uint8_t host, std::uint16_t port) {
  path_address p;
  p.host[0] = std::byte{10};
  p.host[3] = std::byte{host};
  p.host_len = 4;
  p.port = port;
  return p;
}

// The link's faults, each a probability per datagram from the harness's seed, and its
// one-way latency (a reordered datagram is delayed up to 30 ms more).
struct link_config {
  double loss = 0, duplicate = 0, reorder = 0, corrupt = 0;
  duration latency = time::milliseconds(10);

  // False for a probability outside [0, 1] (NaN included) or a negative latency.
  [[nodiscard]] bool valid() const noexcept {
    for (const double p : {loss, duplicate, reorder, corrupt})
      if (!(p >= 0 && p <= 1))
        return false;
    return latency >= duration::zero();
  }
};

// Which way a datagram goes.
enum class dir : std::uint8_t { to_server, to_client };

// A datagram on the link, due at `at`; `order` keeps the sending order among equal times.
struct in_flight {
  std::vector<std::byte> data;
  dir d;
  path_address from;
  std::uint8_t local; // the client's socket (to_client: which one receives it)
  instant at;
  std::uint64_t order;
};

// How a harness is built: its seed, link and the two TLS doubles' behaviour.
struct harness_options {
  std::uint64_t seed = 1;
  link_config link{};
  fake_tls_options client_tls{};
  fake_tls_options server_tls{.side = role::server, .seed = 2};
  bool require_retry = false;
  std::size_t client_cid_length = 8;
};

// A client connection and a server connection behind an endpoint, over `Storage` each
// (held on the heap), on the link and clock above. Neither copied nor moved: the
// connections and the endpoint point into it.
template <class Storage>
class basic_harness {
  using harness = basic_harness;

public:
  explicit basic_harness(harness_options options = {})
      : opts(std::move(options)), ent(opts.seed), rng(opts.seed), cs(1), ss(1),
        client(cs.front().memory()), server(ss.front().memory()), ctls(opts.client_tls),
        stls(opts.server_tls) {
    VTR_ASSERT(opts.link.valid());
    for (std::size_t i = 0; i < key.size(); ++i)
      key[i] = static_cast<std::byte>(opts.seed * 13 + i);
    ccfg.emplace(config{.entropy = random::entropy_ref(ent), .static_key = key});
    ccfg->local_cid_length = opts.client_cid_length;
    scfg.emplace(config{.entropy = random::entropy_ref(ent), .static_key = key});
    slots[0] = &server;
    endpoint_config ec{.connection = *scfg, .tls = factory()};
    ec.require_retry = opts.require_retry;
    ep.emplace(ec, std::span<connection* const>(slots));
  }
  basic_harness(const basic_harness&) = delete;
  basic_harness& operator=(const basic_harness&) = delete;

  // Rebuilds the endpoint after a test changed scfg; `closed` is the endpoint's storage for
  // records of closed connections (it must outlive the endpoint).
  void reconfigure_server(bool require_retry = false, std::span<closed_connection> closed = {}) {
    endpoint_config ec{.connection = *scfg, .tls = factory()};
    ec.require_retry = require_retry;
    ep.reset();
    ep.emplace(ec, std::span<connection* const>(slots), closed);
  }

  bool start() {
    return client.connect(*ccfg, client_tls != nullptr ? *client_tls : ctls, server_addr, now);
  }

  // Sends everything both sides have now.
  // 256 datagrams from one side at one instant is far past any congestion window: a
  // flood (a bug), which `run_until` reports as a failure instead of spinning.
  bool flush() {
    bool any = false;
    int i = 0;
    for (; i < most_at_once; ++i) {
      const auto d = client.send(buf, now);
      if (d.size == 0)
        break;
      any = true;
      ++client_datagrams;
      emit(dir::to_server, std::span(buf.data(), d.size), client_addr[d.local], d.local);
    }
    flooded = flooded || i == most_at_once;
    for (i = 0; i < most_at_once; ++i) {
      const auto d = server.send(std::span(buf).first(server_room), now);
      if (d.size == 0) {
        break;
      }
      any = true;
      ++server_datagrams;
      tap_to = d.to;
      emit(dir::to_client, std::span(buf.data(), d.size), server_addr, local_of(d.to));
      tap_to = server_addr;
    }
    flooded = flooded || i == most_at_once;
    return any;
  }
  int most_at_once = 256;         // more datagrams of one side at one instant are a flood
  std::size_t server_room = 1500; // of the buffers that the server's datagrams are made in
  bool flooded = false;           // set by flush: a side did that
  bool stalled = false;           // set by run_until: virtual time stopped, or a side flooded

  // One step: send, deliver what is due, fire timers; if nothing happened, advance the
  // clock to the next event. False when there is no next event.
  bool step() {
    bool any = flush();
    std::stable_sort(wire.begin(), wire.end(), [](const in_flight& a, const in_flight& b) {
      return a.at != b.at ? a.at < b.at : a.order < b.order;
    });
    while (!wire.empty() && wire.front().at <= now) {
      auto p = std::move(wire.front());
      wire.pop_front();
      deliver(p);
      any = true;
    }
    if (client.next_timeout() <= now) {
      client.on_timeout(now);
      any = true;
    }
    if (server.next_timeout() <= now) {
      server.on_timeout(now);
      any = true;
    }
    if (any)
      return true;
    instant next = std::min(client.next_timeout(), server.next_timeout());
    if (!wire.empty())
      next = std::min(next, wire.front().at);
    if (next == instant::max())
      return false;
    now = std::max(now, next);
    return true;
  }

  // Steps until `done` (called each step; it may drive the application) or `limit` of
  // virtual time passes. False as well when virtual time stops or a side floods (each a
  // bug), which also sets `stalled`: a caller that ignores the result checks that.
  bool run_until(const std::function<bool()>& done, duration limit = time::seconds(60)) {
    const instant end = now + limit;
    instant last = now;
    std::size_t same_instant = 0;
    for (std::size_t i = 0; i < 2'000'000; ++i) {
      if (done())
        return true;
      if (now > end || !step())
        return done();
      // A connection that sends on every call without time passing is a bug (a flood):
      // fail instead of spinning.
      same_instant = now == last ? same_instant + 1 : 0;
      last = now;
      // Virtual time stopped, or a burst no window allows: a connection keeps sending.
      const bool time_stopped = same_instant > 20'000;
      if (time_stopped || flooded) {
        stalled = true;
        return false;
      }
    }
    return false;
  }

  // Steps through every event due within `limit` of virtual time, calling `each` (it may
  // drive the application) before each step, and never moves the clock past it, where
  // run_until would: an idle connection's next event is its idle timeout. False when a
  // side flooded, or events stayed due for `max_steps` steps (a spin).
  bool settle(duration limit, const std::function<void()>& each = {},
              std::size_t max_steps = 100'000) {
    const instant end = now + limit;
    for (std::size_t i = 0; i < max_steps; ++i) {
      if (each)
        each();
      (void)flush();
      if (flooded)
        return false;
      instant next = std::min(client.next_timeout(), server.next_timeout());
      for (const in_flight& p : wire)
        next = std::min(next, p.at);
      if (next > end || !step())
        return !flooded;
    }
    return false;
  }

  bool handshake(duration limit = time::seconds(30)) {
    if (!start())
      return false;
    return run_until([&] { return client.handshake_confirmed() && server.handshake_confirmed(); },
                     limit);
  }

  // Delivers a hand-made datagram to the server (through the endpoint) or the client.
  void inject(dir way, std::span<const std::byte> data, std::uint8_t local = 0) {
    in_flight p{{data.begin(), data.end()},
                way,
                way == dir::to_server ? client_addr[local] : server_addr,
                local,
                now,
                seq++};
    deliver(p);
  }

  // Every event `side` has now.
  std::vector<event> events(connection& side) {
    std::vector<event> out;
    event e;
    while (side.poll_event(e))
      out.push_back(e);
    return out;
  }

  harness_options opts;
  random::seeded_source ent;
  std::array<std::byte, 32> key{};
  std::mt19937_64 rng;
  std::optional<config> ccfg, scfg;
  std::vector<Storage> cs, ss; // one each: the connections' storage, on the heap
  connection client, server;
  fake_tls ctls, stls;
  connection* slots[1]{};
  std::optional<endpoint> ep;
  instant now{1'000'000'000};
  path_address client_addr[2] = {addr(1, 50000), addr(3, 50001)};
  path_address server_addr = addr(2, 443);
  std::deque<in_flight> wire;
  std::uint64_t seq = 0;
  std::size_t client_datagrams = 0, server_datagrams = 0;
  std::size_t replies = 0;
  bool refuse_tls = false;
  std::size_t sessions_done = 0; // sessions the endpoint said were done (memory on demand)
  // Another TLS than the doubles: the client's session, and the server's for each new
  // connection (the real TLS adapter's tests).
  tls_session* client_tls = nullptr;
  std::function<tls_session*()> server_tls;
  // Sees each datagram as it is sent; returning false drops it. `tap_local` is the
  // client's socket it leaves from or goes to, and `tap_to` the address the server sent
  // it to (to_client; the server's address to_server), while the tap runs.
  std::function<bool(dir, std::vector<std::byte>&)> tap;
  std::uint8_t tap_local = 0;
  path_address tap_to = server_addr;
  // Every datagram sent, in order (when record is on).
  bool record = false;
  std::vector<std::pair<dir, std::vector<std::byte>>> log;

private:
  static tls_session* make_tls(void* ctx, std::size_t) noexcept {
    auto* h = static_cast<harness*>(ctx);
    if (h->refuse_tls)
      return nullptr;
    if (h->server_tls)
      return h->server_tls();
    // A slot reused (an evicted handshake) needs a fresh session; the first one is the
    // test's, as it set it up.
    if (h->tls_made++ > 0)
      h->stls = fake_tls(h->opts.server_tls);
    return &h->stls;
  }
  // With memory on demand the endpoint lets each session go when its part is done.
  static void tls_done(void* ctx, std::size_t) noexcept {
    ++static_cast<harness*>(ctx)->sessions_done;
  }
  tls_factory factory() noexcept {
    return {this, &harness::make_tls, requires(Storage & s){s.handshakes;
  }
  ? &harness::tls_done : nullptr
};
} // namespace vtr::quic::testing
int tls_made = 0;

std::uint8_t local_of(const path_address& to) const { return to == client_addr[1] ? 1 : 0; }

double uniform() { return std::uniform_real_distribution<double>(0, 1)(rng); }

void emit(dir d, std::span<const std::byte> data, const path_address& from, std::uint8_t local) {
  std::vector<std::byte> v(data.begin(), data.end());
  if (record)
    log.emplace_back(d, v);
  tap_local = local;
  if (tap && !tap(d, v))
    return;
  const auto& l = opts.link;
  if (l.loss > 0 && uniform() < l.loss)
    return;
  const int copies = l.duplicate > 0 && uniform() < l.duplicate ? 2 : 1;
  for (int c = 0; c < copies; ++c) {
    auto copy = v;
    if (l.corrupt > 0 && uniform() < l.corrupt && !copy.empty())
      copy[rng() % copy.size()] ^= static_cast<std::byte>(1u << (rng() % 8));
    duration delay = l.latency;
    if (l.reorder > 0 && uniform() < l.reorder)
      delay = delay + time::microseconds(static_cast<std::int64_t>(rng() % 30000));
    wire.push_back({std::move(copy), d, from, local, now + delay, seq++});
  }
}

void deliver(in_flight& p) {
  if (p.d == dir::to_server) {
    std::array<std::byte, 1500> reply{};
    const auto r = ep->receive(p.data, p.from, now, reply);
    if (r.reply && r.evicted.host_len == 0) { // who gave way is not on this wire
      ++replies;
      tap_to = p.from;
      emit(dir::to_client, std::span(reply.data(), r.reply), server_addr, p.local);
      tap_to = server_addr;
    }
  } else {
    client.receive(p.data, p.from, p.local, now);
  }
}

std::array<std::byte, 1500> buf{};
}
;

using harness = basic_harness<storage>;

// Bytes of a deterministic pattern, for transfers.
inline std::vector<std::byte> pattern(std::size_t size, std::uint8_t salt = 0) {
  std::vector<std::byte> v(size);
  for (std::size_t i = 0; i < size; ++i)
    v[i] = static_cast<std::byte>((i * 131 + salt + (i >> 8)) & 0xff);
  return v;
}

// Drives a one-way transfer on `id` from `tx` to `rx`; returns the received bytes once
// the FIN is read (or what arrived when the time ran out).
struct transfer {
  connection& tx;
  connection& rx;
  stream_id id;
  std::vector<std::byte> data;
  io::write_mode last = io::flush | io::end;
  std::size_t chunk = 4096;
  std::size_t sent = 0;
  std::vector<std::byte> got{};
  bool fin = false;
  bool rx_known = false;

  bool pump() {
    while (sent < data.size()) {
      const std::size_t n = std::min(chunk, data.size() - sent);
      const bool end = sent + n == data.size();
      auto r = tx.write(id, std::span(data.data() + sent, n), end ? last : io::more);
      if (!r || *r == 0)
        break;
      sent += *r;
    }
    std::array<std::byte, 3000> b{};
    for (;;) {
      bool f = false;
      auto r = rx.read(id, b, f);
      if (!r)
        break;
      got.insert(got.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(*r));
      if (f)
        fin = true;
      if (*r == 0)
        break;
    }
    return fin;
  }
};

} // namespace vtr::quic::testing
