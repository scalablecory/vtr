// tls::stream over simulated streams: the byte_stream contract suite (vtr/io/testing/)
// between a TLS client and server, then what the adapter adds: write modes through TLS
// (flush, close_notify with the last record and the transport's shutdown), coalescing
// while the transport is busy, truncation, handshake failures, KeyUpdate, the states
// before the handshake and after close, and what each failure throws (decision 0096).
#include "rig.hpp"
#include <cstring>
#include <list>
#include <memory>
#include <string>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/testing/write_level_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using rig::bytes;

namespace {

// --- The contract ---------------------------------------------------------------------------

// The contract wants one stream type for both ends: a connection that is a client or a
// server.
struct either {
  rig::client_t* c = nullptr;
  rig::server_t* s = nullptr;
  tls::step receive(std::span<std::byte> in, std::span<std::byte> out) noexcept {
    return c ? c->receive(in, out) : s->receive(in, out);
  }
  tls::result<tls::write_step> write(std::span<const std::byte> d,
                                     std::span<std::byte> o) noexcept {
    return c ? c->write(d, o) : s->write(d, o);
  }
  tls::result<std::size_t> close(std::span<std::byte> o) noexcept {
    return c ? c->close(o) : s->close(o);
  }
  tls::result<std::size_t> start(std::span<std::byte> o) noexcept {
    return c ? c->start(o) : tls::result<std::size_t>(std::size_t{0});
  }
  bool connected() const noexcept { return c ? c->connected() : s->connected(); }
};
using contract_stream = tls::stream<either, sim::stream>;
using contract_state = tls::stream_state<either, sim::stream>;

// The stream a caller not yet converted sees (http's server over TLS): the abort reaches
// it, so a response aborted after its head resets the transport (decision 0096 item 19).
static_assert(io::abortable_stream<io::legacy_stream<contract_stream>>);
static_assert(io::converted_stream<contract_stream>);

struct contract_pair {
  contract_pair(rig::credentials& k, sim::stream a, sim::stream b)
      : ccfg(k.client_config()), scfg(k.server_config()), client(ccfg, cb.storage),
        server(scfg, sb.storage), ce{&client, nullptr}, se{nullptr, &server},
        cs(ce, std::move(a), cb.spans()), ss(se, std::move(b), sb.spans()) {}
  tls::client_config<rig::provider, rig::auth_t> ccfg;
  tls::server_config<rig::provider, rig::signer> scfg;
  rig::buffers cb, sb;
  rig::client_t client;
  rig::server_t server;
  either ce, se;
  contract_state cs, ss;
};

task<void> handshake_into(contract_state& s, bool* connected) {
  *connected = co_await s.handshake();
}

task<void> quiesce_all(std::list<contract_pair>& pairs) {
  for (auto& p : pairs) {
    p.cs.close();
    p.ss.close();
    co_await p.cs.quiesce();
    co_await p.ss.quiesce();
  }
}

struct contract_fixture {
  using stream_type = contract_stream;
  explicit contract_fixture(sim::stream_config c = {}) : w(1), b(w), cfg(c) {}
  ~contract_fixture() { (void)w.run(quiesce_all(pairs)); }
  sim::world w;
  sim::io_backend b;
  fixed_buffer_pool<2048, 512> pool;
  sim::stream_config cfg;
  rig::credentials keys;
  std::list<contract_pair> pairs;

  task<std::pair<contract_stream, contract_stream>> connect() {
    auto [x, y] = sim::make_stream_pair(b, cfg);
    auto& p = pairs.emplace_back(keys, std::move(x), std::move(y));
    bool rc = false, rs = false;
    co_await when_all(handshake_into(p.cs, &rc), handshake_into(p.ss, &rs));
    VTR_ASSERT(rc && rs);
    co_return std::pair{p.cs.handle(), p.ss.handle()};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

bool contract_case(const char* name, sim::stream_config c = {}) {
  contract_fixture f(c);
  auto r = io::testing::run_stream_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 r.suite_case ? r.suite_case : "?", r.expr, r.line);
  return r.ok();
}

} // namespace

TEST_CASE("tls stream contract: written bytes arrive intact") { CHECK(contract_case("transfer")); }
TEST_CASE("tls stream contract: a bulk transfer arrives complete and in order") {
  CHECK(contract_case("bulk"));
}
TEST_CASE("tls stream contract: both directions at once") { CHECK(contract_case("full_duplex")); }
TEST_CASE("tls stream contract: sends of owned buffers arrive in order") {
  CHECK(contract_case("owned_sends"));
}
TEST_CASE("tls stream contract: a half close gives EOF; the other direction goes on") {
  CHECK(contract_case("eof_and_half_close"));
}
TEST_CASE("tls stream contract: a canceled read returns its buffer; the stream goes on") {
  CHECK(contract_case("cancel_pending_read"));
}
TEST_CASE("tls stream contract: a read with a canceled token completes canceled") {
  CHECK(contract_case("precanceled"));
}
TEST_CASE("tls stream contract: the peer's close gives EOF or a reset") {
  CHECK(contract_case("peer_close_gives_eof"));
}
TEST_CASE("tls stream contract: flush, and a write that shuts down after its data") {
  CHECK(contract_case("write_modes"));
}
TEST_CASE("tls stream contract: a shutdown write with no data gives EOF") {
  CHECK(contract_case("shutdown_alone"));
}
TEST_CASE("tls stream contract: gathers, through the fallback, arrive in order and shut down") {
  CHECK(contract_case("gather_sends"));
  CHECK(contract_case("gather_shutdown"));
  CHECK(contract_case("gather_shutdown_empty"));
  CHECK(contract_case("gather_sends_plain"));
  CHECK(contract_case("gather_shutdown_plain"));
}
TEST_CASE("tls stream contract: an abort resets the peer, which never reads end of stream") {
  CHECK(contract_case("abort_resets_peer"));
  CHECK(contract_case("abort_before_read"));
}
TEST_CASE("tls stream contract: operations on a closed end throw state_conflict (closed)") {
  CHECK(contract_case("closed_end_throws"));
}
TEST_CASE("tls stream contract: misuse throws, the lease back in its pool") {
  CHECK(contract_case("misuse_throws"));
}
TEST_CASE("tls stream contract: a write whose token was requested before it sends nothing") {
  CHECK(contract_case("precanceled_write"));
}
TEST_CASE("tls stream contract: over a transport that splits and partly accepts writes") {
  const sim::stream_config rough{.max_chunk = 700, .partial_write = 0.3};
  for (const char* name : io::testing::stream_case_names)
    CHECK(contract_case(name, rough));
}

namespace {
// The device is the transport under the client, whose end is the first one.
struct level_fixture : contract_fixture {
  std::uint64_t told(contract_stream&, contract_stream&) {
    const auto modes = pairs.back().cs.transport().write_modes();
    return modes.more + modes.write + modes.flush + modes.ended;
  }
};
} // namespace

TEST_CASE("tls stream: the write levels' contract") {
  level_fixture levels;
  const auto result = io::testing::run_write_level_contract(levels);
  if (!result.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 result.suite_case ? result.suite_case : "?", result.expr, result.line);
  CHECK(result.ok());
}

// --- What the adapter adds -----------------------------------------------------------------

namespace {

using client_side = rig::side<rig::client_t, sim::stream>;
using server_side = rig::side<rig::server_t, sim::stream>;

// What an operation threw: its kind's name, its code and its detail when it has a domain.
struct thrown {
  std::string kind;
  io::error code{};
  const vtr::error_domain* domain = nullptr;
  std::uint16_t detail = 0;
  bool operator==(const thrown&) const = default;
};

std::string kind_of(const vtr::failure& f) {
  if (dynamic_cast<const vtr::connection_failure*>(&f) != nullptr)
    return "connection_failure";
  if (dynamic_cast<const vtr::protocol_failure*>(&f) != nullptr)
    return "protocol_failure";
  if (dynamic_cast<const vtr::authentication_failure*>(&f) != nullptr)
    return "authentication_failure";
  if (dynamic_cast<const vtr::state_conflict*>(&f) != nullptr)
    return "state_conflict";
  if (dynamic_cast<const vtr::invalid_argument*>(&f) != nullptr)
    return "invalid_argument";
  if (dynamic_cast<const vtr::io_failure*>(&f) != nullptr)
    return "io_failure";
  return "other";
}

thrown seen(const vtr::failure& f) { return {kind_of(f), f.code(), f.domain(), f.detail()}; }

// A failure with an errc and no domain, and one an alert raised.
thrown plain(const char* kind, io::error code) { return {kind, code, nullptr, 0}; }
thrown of_alert(const char* kind, tls::alert a) {
  return {kind, tls::to_errc(a), &tls::alert_domain, static_cast<std::uint16_t>(a)};
}

// How an operation ended: its value (`status`), or what it threw (`failure`).
struct ending {
  io::result<std::size_t> status;
  std::optional<thrown> failure;
};

struct duo {
  explicit duo(std::string_view name = "server.test", std::size_t plain = 16384,
               sim::stream_config c = {})
      : w(3), b(w) {
    keys.server_name = name;
    auto [x, y] = sim::make_stream_pair(b, c);
    client = std::make_unique<client_side>(keys.client_config(), std::move(x), plain);
    server = std::make_unique<server_side>(keys.server_config(), std::move(y), plain);
  }
  ~duo() { (void)w.run(stop()); }
  task<void> stop() {
    client->state.close();
    server->state.close();
    co_await client->state.quiesce();
    co_await server->state.quiesce();
  }
  bool run(task<void> t) { return w.run(std::move(t)); }
  sim::world w;
  sim::io_backend b;
  rig::credentials keys;
  std::unique_ptr<client_side> client;
  std::unique_ptr<server_side> server;
};

// A handshake's end: connected, canceled (false), or what it threw.
struct handshake_end {
  bool connected = false;
  std::optional<thrown> failure;
};

template <class State>
task<void> handshake_one(State& s, handshake_end* r) {
  try {
    r->connected = co_await s.handshake();
  } catch (const vtr::failure& f) {
    r->failure = seen(f);
  }
}

task<void> handshake_both(duo& d, handshake_end* rc, handshake_end* rs) {
  co_await when_all(handshake_one(d.client->state, rc), handshake_one(d.server->state, rs));
}

bool connect(duo& d) {
  handshake_end rc, rs;
  return d.run(handshake_both(d, &rc, &rs)) && rc.connected && rs.connected;
}

lease text_lease(std::string_view s, std::vector<bytes>& keep) {
  keep.emplace_back(s.size() + 1);
  auto l = lease::borrow(keep.back());
  std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
  return l;
}

// Reads until EOF, a value that is not data, or a throw; `got` gets the text, `end` how
// the last read ended. Reads go through the state (a stream handle closes its state when
// it goes).
template <class State>
task<void> read_all(State& s, std::string* got, ending* end, std::size_t chunk = 4096) {
  bytes buf(chunk);
  for (;;) {
    try {
      auto c = co_await s.read(lease::borrow(buf), {});
      end->status = c.status;
      if (!c.status || *c.status == 0)
        break;
      got->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
    } catch (const vtr::failure& f) {
      end->failure = seen(f);
      break;
    }
  }
}

template <class State>
task<void> write_one(State& s, std::string_view text, io::write_mode o, ending* r) {
  std::vector<bytes> keep;
  try {
    auto c = co_await s.write(text_lease(text, keep), {}, o);
    r->status = c.status;
  } catch (const vtr::failure& f) {
    r->failure = seen(f);
  }
}

std::uint32_t total(const sim::stream::mode_counts& w) {
  return w.more + w.write + w.flush + w.ended;
}

task<void> flush_then_shutdown(duo& d, std::string* got, ending* eof, ending* w1, ending* w2,
                               sim::stream::mode_counts* mid) {
  co_await write_one(d.client->state, "first ", io::flush, w1);
  *mid = d.client->state.transport().write_modes();
  co_await write_one(d.client->state, "last", io::flush | io::end, w2);
  co_await read_all(d.server->state, got, eof);
}

} // namespace

TEST_CASE("tls stream: flush reaches the transport; the shutdown write sends its record, "
          "close_notify and the FIN in one transport write") {
  duo d;
  REQUIRE(connect(d));
  auto& ct = d.client->state.transport();
  const auto before = ct.write_modes();
  std::string got;
  ending eof, w1, w2;
  sim::stream::mode_counts mid{};
  REQUIRE(d.run(flush_then_shutdown(d, &got, &eof, &w1, &w2, &mid)));
  CHECK(w1.status.has_value() && *w1.status == 6u);
  CHECK(w2.status.has_value() && *w2.status == 4u);
  CHECK_EQ(mid.flush, before.flush + 1); // the flushed write's transport write said so
  const auto after = ct.write_modes();
  CHECK_EQ(after.ended, 1u);
  CHECK_EQ(total(after), total(mid) + 1); // the record and close_notify in one write
  CHECK_EQ(got, "first last");
  CHECK(eof.status.has_value() && *eof.status == 0u); // close_notify: EOF, not a truncation
  CHECK(d.server->conn.read_closed());
}

namespace {

// A transport whose writes wait at a gate while it is held: a busy transport (a simulated
// stream accepts every write at once). A held write ends with canceled when its token is
// canceled (as a TCP write held by a zero window does). With `fail` set, writes throw
// io_failure (a transport whose device failed).
struct gate {
  bool hold = false;
  bool fail = false;
  sim::world* defer = nullptr;    // when set, every write completes a microsecond later
  sim::world* world = nullptr;    // completes canceled writes
  std::uint32_t hold_after = ~0u; // writes after this many are held
  std::coroutine_handle<> waiting{};
  std::uint32_t writes = 0, reads = 0;
  std::uint64_t accepted = 0;                  // bytes the stream under it took
  io::linked_cancel_source* reading = nullptr; // a read's, while it waits
  bool read_fails = false;                     // the read that ends next
  void fail_read() {
    read_fails = true;
    reading->source().request_cancel();
  }
  void release() {
    hold = false;
    hold_after = ~0u;
    tls::detail::wake(waiting);
  }
};

struct gate_cancel : io::cancel_registration {
  gate* g = nullptr;
  bool canceled = false;
};

struct gated_stream {
  sim::stream s;
  gate* g = nullptr;
  static task<io::completion<std::size_t>> gated_read(gated_stream* self, lease room,
                                                      io::cancel_token t) {
    gate& g = *self->g;
    ++g.reads;
    io::linked_cancel_source cut(t);
    g.reading = &cut;
    auto done = co_await self->s.read(std::move(room), cut.token());
    g.reading = nullptr;
    if (std::exchange(g.read_fails, false))
      vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
    co_return done;
  }
  tls::detail::task_op<io::completion<std::size_t>> read(lease l, io::cancel_token t = {}) {
    return tls::detail::task_op<io::completion<std::size_t>>(gated_read(this, std::move(l), t));
  }
  static task<io::completion<std::size_t>> gated_write(gated_stream* self, lease l,
                                                       io::cancel_token t, io::write_mode o) {
    if (++self->g->writes > self->g->hold_after)
      self->g->hold = true;
    if (gate* g = self->g; g->defer != nullptr) {
      tls::detail::slot_wait w{&g->waiting};
      g->defer->after(vtr::time::microseconds(1), [g] { tls::detail::wake(g->waiting); });
      co_await w;
    }
    gate_cancel link;
    link.g = self->g;
    if (self->g->hold && self->g->world != nullptr)
      (void)t.register_callback(link, [](io::cancel_registration* r) noexcept {
        auto* c = static_cast<gate_cancel*>(r);
        c->canceled = true;
        gate* g = c->g;
        g->world->after(vtr::time::microseconds(0), [g] { tls::detail::wake(g->waiting); });
      });
    while (self->g->hold && !link.canceled) {
      tls::detail::slot_wait w{&self->g->waiting};
      co_await w;
    }
    if (link.canceled)
      co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(l)};
    if (self->g->fail)
      vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
    auto done = co_await self->s.write(std::move(l), t, o);
    if (done.status)
      self->g->accepted += *done.status;
    co_return done;
  }
  tls::detail::task_op<io::completion<std::size_t>> write(lease l, io::cancel_token t = {},
                                                          io::write_mode o = io::write) {
    return tls::detail::task_op<io::completion<std::size_t>>(gated_write(this, std::move(l), t, o));
  }
  void shutdown_write() { s.shutdown_write(); }
  void close() noexcept { s.close(); }
};
static_assert(io::converted_stream<gated_stream>);

// A client over a gated transport, its pump's hook `Hook`, and a server.
template <class Hook = tls::no_pump_hook>
struct basic_gated_duo {
  explicit basic_gated_duo(std::string_view name = "server.test", sim::stream_config c = {},
                           std::size_t client_plain = 16384)
      : w(5), b(w) {
    g.world = &w;
    keys.server_name = name;
    auto [x, y] = sim::make_stream_pair(b, c);
    client = std::make_unique<rig::side<rig::client_t, gated_stream, Hook>>(
        keys.client_config(), gated_stream{std::move(x), &g}, client_plain);
    server =
        std::make_unique<rig::side<rig::server_t, sim::stream>>(keys.server_config(), std::move(y));
  }
  ~basic_gated_duo() {
    g.release();
    (void)w.run(stop());
  }
  task<void> stop() {
    client->state.close();
    server->state.close();
    co_await client->state.quiesce();
    co_await server->state.quiesce();
  }
  sim::world w;
  sim::io_backend b;
  gate g;
  rig::credentials keys;
  std::unique_ptr<rig::side<rig::client_t, gated_stream, Hook>> client;
  std::unique_ptr<rig::side<rig::server_t, sim::stream>> server;
};
using gated_duo = basic_gated_duo<>;

template <class Duo>
task<void> gated_handshake(Duo& d, handshake_end* rc, handshake_end* rs) {
  co_await when_all(handshake_one(d.client->state, rc), handshake_one(d.server->state, rs));
}

template <class Duo>
bool connect(Duo& d) {
  handshake_end rc, rs;
  return d.w.run(gated_handshake(d, &rc, &rs)) && rc.connected && rs.connected;
}

// "a" goes to the transport at once and waits at the gate; "b", "c" and "d" are written
// meanwhile (the last with io::end, which waits for the transport).
template <class Duo>
task<void> burst_writer(Duo& d, ending* last) {
  ending r;
  co_await write_one(d.client->state, "a", io::write, &r);
  co_await write_one(d.client->state, "b", io::write, &r);
  co_await write_one(d.client->state, "c", io::write, &r);
  co_await write_one(d.client->state, "d", io::flush | io::end, last);
}

task<void> burst_reader(gated_duo& d, std::uint32_t* held_writes, std::string* got, ending* eof) {
  *held_writes = d.g.writes; // what reached the transport while the gate was held
  d.g.release();
  co_await read_all(d.server->state, got, eof);
}

task<void> burst(gated_duo& d, ending* last, std::uint32_t* held, std::string* got, ending* eof) {
  co_await when_all(burst_writer(d, last), burst_reader(d, held, got, eof));
}

task<void> flush_writer(gated_duo& d, ending* r, bool* done) {
  co_await write_one(d.client->state, "flushed", io::flush, r);
  *done = true;
}

task<void> flush_releaser(gated_duo& d, bool* done, bool* done_while_held, std::string* got) {
  *done_while_held = *done;
  d.g.release();
  bytes buf(64);
  auto c = co_await d.server->state.read(lease::borrow(buf), {});
  if (c.status)
    got->assign(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
}

task<void> flush_held(gated_duo& d, ending* r, bool* done_while_held, std::string* got) {
  bool done = false;
  co_await when_all(flush_writer(d, r, &done), flush_releaser(d, &done, done_while_held, got));
}

} // namespace

TEST_CASE("tls stream: a flush write completes only once the transport has taken it") {
  gated_duo d;
  REQUIRE(connect(d));
  d.g.hold = true;
  ending r;
  bool done_while_held = true;
  std::string got;
  REQUIRE(d.w.run(flush_held(d, &r, &done_while_held, &got)));
  CHECK(!done_while_held);
  CHECK(r.status.has_value() && *r.status == 7u);
  CHECK_EQ(got, "flushed");
}

TEST_CASE("tls stream: writes made while the transport is busy leave as one record") {
  gated_duo d;
  REQUIRE(connect(d));
  const auto writes = d.g.writes;
  const auto records = d.server->conn.stats().records_received;
  d.g.hold = true;
  ending last, eof;
  std::uint32_t held = 0;
  std::string got;
  REQUIRE(d.w.run(burst(d, &last, &held, &got, &eof)));
  CHECK(last.status.has_value() && *last.status == 1u);
  CHECK_EQ(held, writes + 1); // only "a" had gone to the transport
  CHECK_EQ(got, "abcd");
  CHECK(eof.status.has_value() && *eof.status == 0u);
  CHECK_EQ(d.g.writes, writes + 2); // "a"; then "bcd" and close_notify together
  // Records: "a", "bcd", close_notify.
  CHECK_EQ(d.server->conn.stats().records_received, records + 3);
}

namespace {

// A pump hook that places each seal as an observer would: "s<n>@<place>" for a seal of n
// bytes whose records end at byte <place> of the transport's stream, "w<taken>" for a
// transport write after which the transport has taken <taken> bytes in all. `short_writes`:
// writes after which the last seal's place was not reached.
struct recording_hook {
  std::string told;
  std::uint64_t taken = 0, last_place = 0;
  std::uint32_t short_writes = 0;
  void sealed(std::size_t n, std::size_t queued) noexcept {
    last_place = taken + queued;
    told += "s" + std::to_string(n) + "@" + std::to_string(last_place) + " ";
  }
  void written(std::size_t n) noexcept {
    taken += n;
    if (taken < last_place)
      ++short_writes;
    told += "w" + std::to_string(taken) + " ";
  }
};
using hooked_duo = basic_gated_duo<recording_hook>;
static_assert(tls::pump_hook<recording_hook>);

task<void> hooked_reader(hooked_duo& d, std::string* told_held, std::size_t* held, std::string* got,
                         ending* eof) {
  *told_held = d.client->state.hook().told; // while "a"'s write waits at the gate
  *held = d.client->state.held_plaintext();
  d.g.release();
  co_await read_all(d.server->state, got, eof);
}

task<void> hooked_burst(hooked_duo& d, ending* last, std::string* told_held, std::size_t* held,
                        std::string* got, ending* eof) {
  co_await when_all(burst_writer(d, last), hooked_reader(d, told_held, held, got, eof));
}

// Eight flushed writes of 500 bytes over a transport that accepts part of some writes.
task<void> rough_writer(hooked_duo& d, ending* r) {
  const std::string text(500, 'x');
  for (int i = 0; i < 8; ++i)
    co_await write_one(d.client->state, text, io::flush, r);
  d.client->state.shutdown_write();
}

task<void> rough(hooked_duo& d, ending* r, std::string* got, ending* eof) {
  co_await when_all(rough_writer(d, r), read_all(d.server->state, got, eof));
}

// The sum of the seals `told` names.
std::size_t sealed_sum(const std::string& told) {
  std::size_t sum = 0;
  for (std::size_t at = told.find('s'); at != std::string::npos; at = told.find('s', at + 1))
    sum += std::stoul(told.substr(at + 1));
  return sum;
}

} // namespace

TEST_CASE("tls stream: the pump's hook is told each seal with its records' end in `out`, and "
          "each transport write's bytes taken once it returns") {
  hooked_duo d;
  REQUIRE(connect(d));
  // The handshake's flights were written with no seal; the places count their bytes.
  const std::uint64_t base = d.g.accepted;
  CHECK_EQ(d.client->state.hook().taken, base);
  d.client->state.hook().told.clear();
  d.g.hold = true;
  ending last, eof;
  std::string told_held, got;
  std::size_t held = 0;
  REQUIRE(d.w.run(hooked_burst(d, &last, &told_held, &held, &got, &eof)));
  CHECK_EQ(got, "abcd");
  const auto at = [base](std::uint64_t n) { return std::to_string(base + n); };
  // "a" sealed (a record of 1 + 22 bytes), its write at the gate, not yet told; "b", "c"
  // and "d" held unsealed.
  CHECK_EQ(told_held, "s1@" + at(23) + " ");
  CHECK_EQ(held, 3u);
  // Then "a"'s write returned; "bcd" sealed (25 bytes, ending 48 bytes in), then
  // close_notify (24 bytes) queued behind it, not a seal, and both written at once.
  CHECK_EQ(d.client->state.hook().told,
           "s1@" + at(23) + " w" + at(23) + " s3@" + at(48) + " w" + at(72) + " ");
  CHECK_EQ(d.client->state.held_plaintext(), 0u);
  CHECK_EQ(d.g.accepted, base + 72);
}

TEST_CASE("tls stream: the pump's hook counts a transport write that takes part of `out`") {
  hooked_duo d("server.test", sim::stream_config{.partial_write = 0.5});
  REQUIRE(connect(d));
  d.client->state.hook().told.clear();
  ending r, eof;
  std::string got;
  REQUIRE(d.w.run(rough(d, &r, &got, &eof)));
  CHECK_EQ(got.size(), 4000u);
  const recording_hook& hook = d.client->state.hook();
  CHECK_EQ(sealed_sum(hook.told), 4000u);
  CHECK(hook.short_writes > 0u); // some write left part of a seal's records in `out`
  CHECK_EQ(hook.taken, d.g.accepted);
  CHECK(hook.taken >= hook.last_place); // the last seal's records all went
}

namespace {

// A pump hook that also follows the reads' waits: "f<have>" for the peer's flight, "r<have>/
// <need>" for a record's rest, "n" for the next record.
struct waits_hook {
  std::string told;
  void sealed(std::size_t /*plaintext*/, std::size_t /*queued*/) noexcept {}
  void written(std::size_t /*bytes*/) noexcept {}
  void reading(const tls::read_wait& wait) noexcept {
    switch (wait.what) {
    case tls::read_wait::on::peer_flight:
      told += "f" + std::to_string(wait.have) + " ";
      break;
    case tls::read_wait::on::record_rest:
      told += "r" + std::to_string(wait.have) + "/" + std::to_string(wait.need) + " ";
      break;
    case tls::read_wait::on::next_record:
      told += "n" + std::to_string(wait.have) + " ";
      break;
    }
  }
};
using waits_duo = basic_gated_duo<waits_hook>;
static_assert(tls::read_wait_hook<waits_hook>);
static_assert(!tls::read_wait_hook<recording_hook>);

task<void> served_hello(waits_duo& d, std::string* got, ending* eof) {
  ending r;
  co_await when_all(write_one(d.server->state, "hello", io::flush | io::end, &r),
                    read_all(d.client->state, got, eof));
}

// The words of `told`, in order.
std::vector<std::string> told_words(const std::string& told) {
  std::vector<std::string> words;
  for (std::size_t at = 0; at < told.size();) {
    const std::size_t end = told.find(' ', at);
    words.push_back(told.substr(at, end - at));
    at = end + 1;
  }
  return words;
}

} // namespace

TEST_CASE("tls stream: a read tells its hook what it waits on: the peer's flight, then a "
          "record's rest with the record's length, or the next record") {
  // Pieces of at most 4 bytes, so a record's header and its rest come apart.
  waits_duo d("server.test", sim::stream_config{.max_chunk = 4});
  REQUIRE(connect(d));
  const auto shake = told_words(d.client->state.hook().told);
  REQUIRE(!shake.empty());
  CHECK_EQ(shake.front(), "f0"); // the ServerHello, before any byte of it
  for (const auto& word : shake)
    CHECK_EQ(word.front(), 'f');
  d.client->state.hook().told.clear();
  std::string got;
  ending eof;
  REQUIRE(d.w.run(served_hello(d, &got, &eof)));
  CHECK_EQ(got, "hello");
  const auto words = told_words(d.client->state.hook().told);
  REQUIRE(!words.empty());
  CHECK_EQ(words.front(), "n0");
  // "hello" is a record of 5 + 1 + 16 bytes after its 5-byte header: 27 in all.
  bool rest_with_length = false;
  for (const auto& word : words) {
    if (word.front() != 'r')
      continue;
    const std::size_t slash = word.find('/');
    const std::size_t have = std::stoul(word.substr(1, slash - 1));
    const std::size_t need = std::stoul(word.substr(slash + 1));
    CHECK(have > 0u);
    if (have >= 5u) {
      CHECK(need > have);
      rest_with_length = rest_with_length || need == 27u;
    } else {
      CHECK_EQ(need, 0u); // the header not whole yet
    }
  }
  CHECK(rest_with_length);
}

namespace {

task<void> truncate_then_read(duo& d, std::string* got, ending* end) {
  ending r;
  co_await write_one(d.client->state, "partial", io::flush, &r);
  d.client->state.transport().shutdown_write(); // a FIN without close_notify
  co_await read_all(d.server->state, got, end);
}

} // namespace

TEST_CASE("tls stream: the transport's EOF without close_notify is a truncation (6.1)") {
  duo d;
  REQUIRE(connect(d));
  std::string got;
  ending end;
  REQUIRE(d.run(truncate_then_read(d, &got, &end)));
  CHECK_EQ(got, "partial");
  REQUIRE(end.failure.has_value());
  CHECK(*end.failure == plain("connection_failure", io::error::connection_reset));
  CHECK(!d.server->state.failure().has_value()); // no alert: the transport ended
}

namespace {

// A peer that answers the ClientHello with a plaintext close_notify alert record.
task<void> close_notify_peer(sim::stream& raw) {
  std::vector<bytes> keep;
  keep.emplace_back(8);
  auto l = lease::borrow(keep.back());
  const std::byte record[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},
                              std::byte{2},  std::byte{1}, std::byte{0}};
  std::memcpy(l.append(sizeof record).data(), record, sizeof record);
  (void)co_await raw.write(std::move(l));
}

task<void> handshake_against(client_side& c, sim::stream& raw, handshake_end* r) {
  co_await when_all(handshake_one(c.state, r), close_notify_peer(raw));
  c.state.close();
  co_await c.state.quiesce();
}

} // namespace

// rfc8446 survey row 145: the core reports close_notify during the handshake as
// peer_closed (tls_peer_test); for the handshake's caller it is the end of the handshake.
TEST_CASE("tls stream: close_notify during the handshake fails it with connection_reset "
          "(survey 145)") {
  sim::world w(3);
  sim::io_backend b(w);
  rig::credentials keys;
  auto [x, y] = sim::make_stream_pair(b, {});
  auto client = std::make_unique<client_side>(keys.client_config(), std::move(x), 16384);
  handshake_end rc;
  REQUIRE(w.run(handshake_against(*client, y, &rc)));
  REQUIRE(rc.failure.has_value());
  CHECK(*rc.failure == plain("connection_failure", io::error::connection_reset));
  CHECK(!client->state.handshake_done());
  CHECK(!client->state.failure().has_value()); // not an alert of ours or an error alert
}

TEST_CASE("tls stream: a failed handshake throws the alert's kind on both sides") {
  // The second time every transport write accepts only part: the alert's record still
  // goes out whole.
  for (const double partial : {0.0, 1.0}) {
    duo d("wrong.test", 16384, sim::stream_config{.partial_write = partial});
    handshake_end rc, rs;
    REQUIRE(d.run(handshake_both(d, &rc, &rs)));
    const thrown refused = of_alert("authentication_failure", tls::alert::bad_certificate);
    REQUIRE(rc.failure.has_value());
    CHECK(*rc.failure == refused);
    CHECK(d.client->state.failure() == tls::alert::bad_certificate);
    CHECK(!d.client->state.peer_failed());
    REQUIRE(rs.failure.has_value());
    CHECK(*rs.failure == refused); // the alert went out, and the peer throws its kind
    CHECK(d.server->state.failure() == tls::alert::bad_certificate);
    CHECK(d.server->state.peer_failed());
  }
}

TEST_CASE("tls stream: an alert written while the transport is busy goes out whole") {
  // The client's transport completes each write later and accepts only part of it: the
  // connection has failed by the time the first part completes, and the rest still goes.
  gated_duo d("wrong.test", sim::stream_config{.partial_write = 1.0});
  d.g.defer = &d.w;
  handshake_end rc, rs;
  REQUIRE(d.w.run(gated_handshake(d, &rc, &rs)));
  REQUIRE(rc.failure.has_value());
  CHECK(d.client->state.failure() == tls::alert::bad_certificate);
  REQUIRE(rs.failure.has_value());
  CHECK(d.server->state.failure() == tls::alert::bad_certificate);
  CHECK(d.server->state.peer_failed());
}

namespace {

task<void> write_big(duo& d, std::size_t n, ending* r) {
  const std::string text(n, 'z');
  co_await write_one(d.client->state, text, io::flush | io::end, r);
}

task<void> big_shutdown_write(duo& d, std::size_t n, ending* w, std::string* got, ending* eof) {
  co_await when_all(write_big(d, n, w), read_all(d.server->state, got, eof));
}

} // namespace

TEST_CASE("tls stream: a shutdown write larger than `out` sends all of it before the FIN") {
  duo d("server.test", 65536); // `plain` holds it; `out` (two records) does not
  REQUIRE(connect(d));
  constexpr std::size_t n = 60000;
  ending w, eof;
  std::string got;
  REQUIRE(d.run(big_shutdown_write(d, n, &w, &got, &eof)));
  CHECK(w.status.has_value() && *w.status == n);
  CHECK_EQ(got.size(), n);
  CHECK(eof.status.has_value() && *eof.status == 0u);
  CHECK_EQ(d.client->state.transport().write_modes().ended, 1u);
}

namespace {

task<void> small_reads(duo& d, std::string* got, std::vector<std::size_t>* sizes) {
  ending r;
  co_await write_one(d.client->state, "0123456789", io::flush | io::end, &r);
  bytes buf(4);
  for (;;) {
    auto c = co_await d.server->state.read(lease::borrow(buf), {});
    if (!c.status || *c.status == 0)
      break;
    sizes->push_back(*c.status);
    got->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

} // namespace

TEST_CASE("tls stream: a record larger than the read's room is returned over several reads") {
  duo d;
  REQUIRE(connect(d));
  std::string got;
  std::vector<std::size_t> sizes;
  REQUIRE(d.run(small_reads(d, &got, &sizes)));
  CHECK_EQ(got, "0123456789");
  CHECK((sizes == std::vector<std::size_t>{4, 4, 2}));
}

namespace {

// Each operation's end, in order: a read, a write, shutdown_write() and update_key().
task<void> misuse(duo& d, std::vector<thrown>* out) {
  std::vector<bytes> keep;
  bytes buf(16);
  auto& s = d.client->state;
  try {
    (void)co_await s.read(lease::borrow(buf), {});
  } catch (const vtr::failure& f) {
    out->push_back(seen(f));
  }
  try {
    (void)co_await s.write(text_lease("x", keep), {}, io::write);
  } catch (const vtr::failure& f) {
    out->push_back(seen(f));
  }
  try {
    s.shutdown_write();
  } catch (const vtr::failure& f) {
    out->push_back(seen(f));
  }
  try {
    (void)s.update_key(false);
  } catch (const vtr::failure& f) {
    out->push_back(seen(f));
  }
}

task<void> close_then(duo& d, std::vector<thrown>* out) {
  d.client->state.close();
  co_await misuse(d, out);
}

task<void> second_handshake(duo& d, handshake_end* r) {
  co_await handshake_one(d.client->state, r);
}

} // namespace

TEST_CASE("tls stream: before the handshake nothing is read or written; after close neither") {
  duo d;
  std::vector<thrown> errors;
  REQUIRE(d.run(misuse(d, &errors)));
  const thrown early = plain("state_conflict", io::error::not_connected);
  CHECK((errors == std::vector<thrown>{early, early, early, early}));
  REQUIRE(connect(d));
  handshake_end again;
  REQUIRE(d.run(second_handshake(d, &again)));
  REQUIRE(again.failure.has_value());
  CHECK(*again.failure == plain("invalid_argument", io::error::invalid_argument));
  errors.clear();
  REQUIRE(d.run(close_then(d, &errors)));
  const thrown closed = plain("state_conflict", io::error::closed);
  CHECK((errors == std::vector<thrown>{closed, closed, closed, closed}));
}

namespace {

// Injects a record the server cannot open (application data under no key it has): its
// MAC check fails.
task<void> forged_record(duo& d) {
  std::vector<bytes> keep;
  keep.emplace_back(64);
  auto forged = lease::borrow(keep.back());
  auto rec = forged.append(5 + 32);
  std::memset(rec.data(), 0x5a, rec.size());
  rec[0] = std::byte{23};
  rec[1] = std::byte{3};
  rec[2] = std::byte{3};
  rec[3] = std::byte{0};
  rec[4] = std::byte{32};
  (void)co_await d.client->state.transport().write(std::move(forged));
}

// The server reads the forged record, then tries every operation again; the client reads
// the server's alert, then writes.
task<void> after_alert(duo& d, ending* server_read, std::vector<thrown>* server_after,
                       ending* client_read, ending* client_write) {
  co_await forged_record(d);
  std::string ignored;
  co_await read_all(d.server->state, &ignored, server_read);
  std::vector<bytes> keep;
  bytes buf(16);
  auto& s = d.server->state;
  try {
    (void)co_await s.read(lease::borrow(buf), {});
  } catch (const vtr::failure& f) {
    server_after->push_back(seen(f));
  }
  try {
    (void)co_await s.write(text_lease("x", keep), {}, io::write);
  } catch (const vtr::failure& f) {
    server_after->push_back(seen(f));
  }
  try {
    s.shutdown_write();
  } catch (const vtr::failure& f) {
    server_after->push_back(seen(f));
  }
  co_await read_all(d.client->state, &ignored, client_read);
  co_await write_one(d.client->state, "late", io::flush, client_write);
}

} // namespace

TEST_CASE("tls stream: after a fatal alert every operation throws the alert's kind") {
  duo d;
  REQUIRE(connect(d));
  ending server_read, client_read, client_write;
  std::vector<thrown> server_after;
  REQUIRE(d.run(after_alert(d, &server_read, &server_after, &client_read, &client_write)));
  const thrown mac = of_alert("authentication_failure", tls::alert::bad_record_mac);
  REQUIRE(server_read.failure.has_value());
  CHECK(*server_read.failure == mac);
  CHECK(!d.server->state.peer_failed());
  CHECK((server_after == std::vector<thrown>{mac, mac, mac})); // broken: the same, each time
  REQUIRE(client_read.failure.has_value());                    // the alert reached the client
  CHECK(*client_read.failure == mac);
  CHECK(d.client->state.peer_failed());
  REQUIRE(client_write.failure.has_value());
  CHECK(*client_write.failure == mac);
}

namespace {

task<void> key_update_exchange(duo& d, std::string* got, ending* end,
                               std::uint32_t* sent_while_reading) {
  ending r;
  VTR_ASSERT(d.server->state.update_key(true));
  co_await write_one(d.server->state, "after the update", io::flush, &r);
  std::string on_client;
  bytes buf(64);
  const auto before = total(d.client->state.transport().write_modes());
  auto c = co_await d.client->state.read(lease::borrow(buf), {});
  *sent_while_reading = total(d.client->state.transport().write_modes()) - before;
  if (c.status)
    on_client.assign(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  // The client answered the request while reading; its data goes under its new key.
  co_await write_one(d.client->state, on_client, io::flush | io::end, &r);
  co_await read_all(d.server->state, got, end);
}

} // namespace

TEST_CASE("tls stream: a KeyUpdate request is answered by the reading side (4.6.3)") {
  duo d;
  REQUIRE(connect(d));
  std::string got;
  ending end;
  std::uint32_t sent_while_reading = 0;
  REQUIRE(d.run(key_update_exchange(d, &got, &end, &sent_while_reading)));
  CHECK_EQ(sent_while_reading, 1u); // the answer left before the client wrote anything
  CHECK_EQ(got, "after the update");
  CHECK(end.status.has_value() && *end.status == 0u);
  CHECK_EQ(d.server->conn.stats().key_updates_sent, 1u);
  CHECK_EQ(d.client->conn.stats().key_updates_received, 1u);
  CHECK_EQ(d.client->conn.stats().key_updates_sent, 1u);
  CHECK_EQ(d.server->conn.stats().key_updates_received, 1u);
}

// --- The transport's failures ----------------------------------------------------------------

TEST_CASE("tls stream: a transport's thrown failure is thrown again with its kind and code") {
  gated_duo d;
  REQUIRE(connect(d));
  d.g.fail = true;
  ending flushed, later;
  REQUIRE(d.w.run(write_one(d.client->state, "lost", io::flush, &flushed)));
  REQUIRE(flushed.failure.has_value()); // the pump's transport write threw; the flush saw it
  CHECK(*flushed.failure == plain("io_failure", io::error::io_failure));
  REQUIRE(d.w.run(write_one(d.client->state, "later", io::write, &later)));
  REQUIRE(later.failure.has_value()); // the output stays ended
  CHECK(*later.failure == plain("io_failure", io::error::io_failure));
}

namespace {

// The server's transport itself (not its TLS) reads what the client's abort left: the
// first record or failure it gets.
task<void> raw_read_after_abort(duo& d, ending* raw) {
  d.client->state.abort();
  bytes buf(64);
  try {
    auto c = co_await d.server->state.transport().read(lease::borrow(buf));
    raw->status = c.status;
  } catch (const vtr::failure& f) {
    raw->failure = seen(f);
  }
}

} // namespace

TEST_CASE("tls stream: abort() aborts the transport, with no close_notify before the reset") {
  duo d;
  REQUIRE(connect(d));
  ending raw;
  REQUIRE(d.run(raw_read_after_abort(d, &raw)));
  REQUIRE(raw.failure.has_value()); // a reset: not end of stream, not a close_notify record
  CHECK(*raw.failure == plain("connection_failure", io::error::connection_reset));
}

// --- Cancellation while waiting for room in `out` -------------------------------------------

namespace {

task<void> sim_sleep(sim::world& w, std::uint64_t us) {
  std::coroutine_handle<> h{};
  tls::detail::slot_wait s{&h};
  w.after(vtr::time::microseconds(us), [&h] { tls::detail::wake(h); });
  co_await s;
}

struct cancel_probe {
  io::cancel_source src;
  bool sent = false, done = false, done_after_cancel = false;
  ending status;
  handshake_end hs;
};

// The client's transport takes nothing (the gate is held) and the client writes more than
// `out` holds, so the pump seals records until only `reserve` is left; update_key() then
// finds no room (false). The server asks for a KeyUpdate and sends data: the client's read
// answers the request into the reserve, and must then wait for room in `out` before it
// can read on (tls answers one request between two writes of data, so a flood of requests
// alone would not fill `out`).
task<void> fill_out(gated_duo& d, cancel_probe* p, bool* no_room) {
  std::vector<bytes> keep;
  (void)co_await d.client->state.write(text_lease(std::string(40000, 'f'), keep), {}, io::write);
  *no_room = !d.client->state.update_key(false);
  VTR_ASSERT(d.server->state.update_key(true));
  ending r;
  co_await write_one(d.server->state, "data", io::flush, &r);
  p->sent = true;
}

task<void> canceled_reader(gated_duo& d, cancel_probe* p) {
  bytes buf(64);
  try {
    auto c = co_await d.client->state.read(lease::borrow(buf), p->src.token());
    p->status.status = c.status;
  } catch (const vtr::failure& f) {
    p->status.failure = seen(f);
  }
  p->done = true;
}

// Waits for `ready`, cancels, and 100 ms later notes whether the operation completed;
// then lets everything end.
task<void> canceler(gated_duo& d, cancel_probe* p, const bool* ready) {
  while (!*ready)
    co_await sim_sleep(d.w, 100);
  co_await sim_sleep(d.w, 1000);
  p->src.request_cancel();
  co_await sim_sleep(d.w, 100000);
  p->done_after_cancel = p->done;
  d.g.release();
  d.client->state.close();
  d.server->state.close();
}

task<void> fill_and_cancel(gated_duo& d, cancel_probe* p, bool* no_room) {
  co_await when_all(fill_out(d, p, no_room), canceled_reader(d, p), canceler(d, p, &p->sent));
}

task<void> canceled_handshake(gated_duo& d, cancel_probe* p) {
  try {
    p->hs.connected = co_await d.client->state.handshake(p->src.token());
  } catch (const vtr::failure& f) {
    p->hs.failure = seen(f);
  }
  p->done = true;
}

task<void> handshake_and_cancel(gated_duo& d, cancel_probe* p, handshake_end* rs,
                                const bool* ready) {
  co_await when_all(canceled_handshake(d, p), handshake_one(d.server->state, rs),
                    canceler(d, p, ready));
}

task<void> watch_failure(gated_duo& d, bool* failed) {
  while (!d.client->state.failure().has_value())
    co_await sim_sleep(d.w, 100);
  *failed = true;
}

task<void> fail_and_cancel(gated_duo& d, cancel_probe* p, handshake_end* rs, bool* failed) {
  co_await when_all(watch_failure(d, failed), handshake_and_cancel(d, p, rs, failed));
}

// A flush write waits at the gate until its token is canceled, which cancels the pump's
// transport write; a write that did not ask for it then finds the output ended.
task<void> cancel_then_write(gated_duo& d, cancel_probe* p, ending* later) {
  std::vector<bytes> keep;
  auto c = co_await d.client->state.write(text_lease("held", keep), p->src.token(), io::flush);
  p->status.status = c.status;
  co_await write_one(d.client->state, "after", io::write, later);
}

task<void> cancel_soon(gated_duo& d, cancel_probe* p) {
  co_await sim_sleep(d.w, 1000);
  p->src.request_cancel();
}

task<void> cancel_and_write(gated_duo& d, cancel_probe* p, ending* later) {
  co_await when_all(cancel_then_write(d, p, later), cancel_soon(d, p));
}

} // namespace

TEST_CASE("tls stream: a read waiting for room in `out` observes its cancel token") {
  gated_duo d("server.test", {}, 65536); // `plain` holds more than `out`
  REQUIRE(connect(d));
  d.g.hold = true;
  cancel_probe p;
  bool no_room = false;
  REQUIRE(d.w.run(fill_and_cancel(d, &p, &no_room)));
  CHECK(p.sent);
  CHECK(no_room); // update_key() with no room in `out` is false, not a throw
  CHECK(p.done_after_cancel);
  CHECK(!p.status.failure.has_value());
  REQUIRE(!p.status.status.has_value());
  CHECK(p.status.status.error() == io::error::canceled); // a value for the read that asked
}

namespace {

// What happens to a read that waits for room in `out`, in this order.
struct room_case {
  bool peer_ends = false;  // the server ends its side: close_notify and the end of the stream
  bool peer_sends = false; // the server sends more than `in` holds
  bool cancels = false;
  bool abandons = false;   // the read's task is destroyed, and another read begins
  bool partly = false;     // first one transport write goes, and the next is held
  bool fails = false;      // the transport's writes fail
  bool read_fails = false; // the transport's read, once
};
struct room_end {
  cancel_probe probe, second;
  bool no_room = false, waited = false, early = false;
  std::uint32_t more_reads = 0; // of the transport, while it waited on
  std::string got, rest;
  ending eof, last, read;
};

task<void> in_room_case(gated_duo& d, room_case what, room_end* r) {
  co_await fill_out(d, &r->probe, &r->no_room);
  auto reading = canceled_reader(d, &r->probe);
  reading.handle().resume();
  co_await sim_sleep(d.w, 1000);
  ending more;
  if (what.peer_sends)
    co_await write_one(d.server->state, std::string(40000, 'm'), io::flush, &more);
  if (what.peer_ends)
    d.server->state.shutdown_write();
  const std::uint32_t reads = d.g.reads;
  if (what.read_fails)
    d.g.fail_read();
  co_await sim_sleep(d.w, 1000);
  r->waited = !r->probe.done;
  r->more_reads = d.g.reads - reads;
  if (what.cancels)
    r->probe.src.request_cancel();
  if (what.abandons) {
    reading = canceled_reader(d, &r->second);
    reading.handle().resume();
  }
  if (what.partly) {
    d.g.hold = false;
    d.g.hold_after = d.g.writes;
    tls::detail::wake(d.g.waiting);
  }
  co_await sim_sleep(d.w, 1000);
  r->early = r->probe.done;
  d.g.fail = what.fails;
  d.g.release();
  co_await write_one(d.client->state, "after", io::flush | io::end, &r->last);
  if (r->last.failure) {
    co_await sim_sleep(d.w, 1000);
    r->early = r->probe.done;
    d.client->state.close(); // or the server waits for the rest
  }
  co_await read_all(d.server->state, &r->got, &r->eof);
  co_await sim_sleep(d.w, 1000);
  if (!what.peer_ends)
    d.server->state.shutdown_write();
  co_await read_all(d.client->state, &r->rest, &r->read);
}

const std::string whole = std::string(40000, 'f') + "after";

} // namespace

TEST_CASE("tls stream: a canceled read that waited for room in `out` leaves the output whole") {
  gated_duo d("server.test", {}, 65536);
  REQUIRE(connect(d));
  d.g.hold = true;
  room_end r;
  REQUIRE(d.w.run(in_room_case(d, {.cancels = true}, &r)));
  CHECK(r.no_room);
  CHECK(r.waited);
  REQUIRE(!r.probe.status.status.has_value());
  CHECK(r.probe.status.status.error() == io::error::canceled);
  CHECK(!r.last.failure.has_value());
  CHECK(r.got == whole);
  CHECK(r.eof.status.has_value() && *r.eof.status == 0u);
  CHECK_EQ(r.rest, "data"); // and the next read goes on
  CHECK(r.read.status.has_value() && *r.read.status == 0u);
}

TEST_CASE("tls stream: a read that waited for room in `out` goes on when there is room") {
  gated_duo d("server.test", {}, 65536);
  REQUIRE(connect(d));
  d.g.hold = true;
  room_end r;
  REQUIRE(d.w.run(in_room_case(d, {.partly = true}, &r)));
  CHECK(r.waited);
  CHECK(r.early); // while the output's rest still waits
  CHECK(r.probe.status.status.has_value() && *r.probe.status.status == 4u); // "data"
  CHECK(r.got == whole);
}

TEST_CASE("tls stream: a read that waits for room in `out` gets what has come when the output "
          "fails") {
  gated_duo d("server.test", {}, 65536);
  REQUIRE(connect(d));
  d.g.hold = true;
  room_end r;
  REQUIRE(d.w.run(in_room_case(d, {.fails = true}, &r)));
  CHECK(r.waited);
  CHECK(r.early); // without the transport's end
  CHECK(r.probe.status.status.has_value() && *r.probe.status.status == 4u); // "data"
  CHECK(r.last.failure.has_value());
}

TEST_CASE("tls stream: the peer's end while a read waits for room in `out` loses nothing") {
  gated_duo d("server.test", {}, 65536);
  REQUIRE(connect(d));
  d.g.hold = true;
  room_end r;
  REQUIRE(d.w.run(in_room_case(d, {.peer_ends = true}, &r)));
  CHECK(r.waited);
  CHECK(r.probe.status.status.has_value() && *r.probe.status.status == 4u); // "data"
  CHECK(r.got == whole);
  CHECK(r.read.status.has_value() && *r.read.status == 0u); // close_notify, no truncation
}

TEST_CASE("tls stream: a failure of the transport while a read waits for room in `out` comes "
          "behind what had arrived") {
  gated_duo d("server.test", {}, 65536);
  REQUIRE(connect(d));
  d.g.hold = true;
  room_end r;
  REQUIRE(d.w.run(in_room_case(d, {.read_fails = true}, &r)));
  CHECK(r.waited);
  CHECK(r.probe.status.status.has_value() && *r.probe.status.status == 4u); // "data"
  CHECK(r.got == whole);
  CHECK_EQ(r.rest, "");
  REQUIRE(r.read.failure.has_value());
  CHECK(*r.read.failure == plain("io_failure", io::error::io_failure));
  ending again; // told once, and then the transport is asked again, which has the peer's end
  REQUIRE(d.w.run(read_all(d.client->state, &r.rest, &again)));
  CHECK(!again.failure.has_value());
  CHECK(again.status.has_value() && *again.status == 0u);
  CHECK_EQ(r.more_reads, 0u); // one that fails at once would be asked without an end
}

TEST_CASE("tls stream: a canceled read that waits for room ends also behind the peer's end, or "
          "a full `in`") {
  for (const bool ends : {true, false}) {
    gated_duo d("server.test", {}, 65536);
    REQUIRE(connect(d));
    d.g.hold = true;
    room_end r;
    REQUIRE(
        d.w.run(in_room_case(d, {.peer_ends = ends, .peer_sends = !ends, .cancels = true}, &r)));
    CHECK(r.waited);
    REQUIRE(!r.probe.status.status.has_value());
    CHECK(r.probe.status.status.error() == io::error::canceled);
    CHECK(r.last.failure.has_value()); // no transport read to end, so the output did
  }
}

TEST_CASE("tls stream: an abandoned read that waited for room in `out` leaves the output whole") {
  gated_duo d("server.test", {}, 65536);
  REQUIRE(connect(d));
  d.g.hold = true;
  room_end r;
  REQUIRE(d.w.run(in_room_case(d, {.abandons = true}, &r)));
  CHECK(r.waited);
  CHECK(r.second.status.status.has_value() && *r.second.status.status == 4u); // from `in`
  REQUIRE(r.read.failure.has_value()); // the transport read is not ours any more
  CHECK(*r.read.failure == plain("io_failure", io::error::io_failure));
  CHECK(r.got == whole);
}

TEST_CASE("tls stream: an operation that did not ask for the cancellation that ended the "
          "output throws state_conflict (canceled)") {
  gated_duo d;
  REQUIRE(connect(d));
  d.g.hold = true;
  cancel_probe p;
  ending later;
  REQUIRE(d.w.run(cancel_and_write(d, &p, &later)));
  REQUIRE(!p.status.status.has_value());
  CHECK(p.status.status.error() == io::error::canceled); // a value for the write that asked
  REQUIRE(later.failure.has_value());
  CHECK(*later.failure == plain("state_conflict", io::error::canceled));
}

TEST_CASE("tls stream: a handshake waiting for its flight to leave observes its cancel token") {
  gated_duo d;
  d.g.hold = true; // the ClientHello waits at the gate
  cancel_probe p;
  handshake_end rs;
  const bool ready = true;
  REQUIRE(d.w.run(handshake_and_cancel(d, &p, &rs, &ready)));
  CHECK(p.done_after_cancel);
  CHECK(!p.hs.connected); // false: canceled, a value
  CHECK(!p.hs.failure.has_value());
}

TEST_CASE("tls stream: a failed handshake waiting for its alert to leave observes its token") {
  gated_duo d("wrong.test");
  d.g.hold_after = 1; // the ClientHello goes; the alert waits at the gate
  cancel_probe p;
  handshake_end rs;
  bool failed = false;
  REQUIRE(d.w.run(fail_and_cancel(d, &p, &rs, &failed)));
  CHECK(d.client->state.failure() == tls::alert::bad_certificate);
  CHECK(p.done_after_cancel);
  REQUIRE(p.hs.failure.has_value());
  CHECK(*p.hs.failure == of_alert("authentication_failure", tls::alert::bad_certificate));
}
