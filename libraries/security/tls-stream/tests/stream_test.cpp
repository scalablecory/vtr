// tls::stream over simulated streams: the byte_stream contract suite (vtr/io/testing/)
// between a TLS client and server, then what the adapter adds: write options through TLS
// (flush, close_notify with the last record and the transport's shutdown), coalescing
// while the transport is busy, truncation, handshake failures, KeyUpdate and the states
// before the handshake and after close.
#include "rig.hpp"
#include <cstring>
#include <list>
#include <memory>
#include <string>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/stream_contract.hpp>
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
using contract_stream = tls::stream<either, sim::legacy::stream>;

struct contract_pair {
  contract_pair(rig::credentials& k, sim::legacy::stream a, sim::legacy::stream b)
      : ccfg(k.client_config()), scfg(k.server_config()), client(ccfg, cb.storage),
        server(scfg, sb.storage), ce{&client, nullptr}, se{nullptr, &server},
        cs(ce, std::move(a), cb.spans()), ss(se, std::move(b), sb.spans()) {}
  tls::client_config<rig::provider, rig::auth_t> ccfg;
  tls::server_config<rig::provider, rig::signer> scfg;
  rig::buffers cb, sb;
  rig::client_t client;
  rig::server_t server;
  either ce, se;
  tls::stream_state<either, sim::legacy::stream> cs, ss;
};

task<void> handshake_into(tls::stream_state<either, sim::legacy::stream>& s, io::result<void>* r) {
  *r = co_await s.handshake();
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
  explicit contract_fixture(sim::legacy::stream_config c = {}) : w(1), b(w), cfg(c) {}
  ~contract_fixture() { (void)w.run(quiesce_all(pairs)); }
  sim::world w;
  sim::io_backend b;
  fixed_buffer_pool<2048, 512> pool;
  sim::legacy::stream_config cfg;
  rig::credentials keys;
  std::list<contract_pair> pairs;

  task<std::pair<contract_stream, contract_stream>> connect() {
    auto [x, y] = sim::legacy::make_stream_pair(b, cfg);
    auto& p = pairs.emplace_back(keys, std::move(x), std::move(y));
    io::result<void> rc, rs;
    co_await when_all(handshake_into(p.cs, &rc), handshake_into(p.ss, &rs));
    VTR_ASSERT(rc.has_value() && rs.has_value());
    co_return std::pair{p.cs.handle(), p.ss.handle()};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

bool contract_case(const char* name, sim::legacy::stream_config c = {}) {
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
  CHECK(contract_case("write_options"));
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
TEST_CASE("tls stream contract: over a transport that splits and partly accepts writes") {
  const sim::legacy::stream_config rough{.max_chunk = 700, .partial_write = 0.3};
  for (const char* name : io::testing::stream_case_names)
    CHECK(contract_case(name, rough));
}

// --- What the adapter adds -----------------------------------------------------------------

namespace {

using client_side = rig::side<rig::client_t, sim::legacy::stream>;
using server_side = rig::side<rig::server_t, sim::legacy::stream>;

struct duo {
  explicit duo(std::string_view name = "server.test", std::size_t plain = 16384,
               sim::legacy::stream_config c = {})
      : w(3), b(w) {
    keys.server_name = name;
    auto [x, y] = sim::legacy::make_stream_pair(b, c);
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

template <class State>
task<void> handshake_one(State& s, io::result<void>* r) {
  *r = co_await s.handshake();
}

task<void> handshake_both(duo& d, io::result<void>* rc, io::result<void>* rs) {
  co_await when_all(handshake_one(d.client->state, rc), handshake_one(d.server->state, rs));
}

bool connect(duo& d) {
  io::result<void> rc, rs;
  return d.run(handshake_both(d, &rc, &rs)) && rc.has_value() && rs.has_value();
}

lease text_lease(std::string_view s, std::vector<bytes>& keep) {
  keep.emplace_back(s.size() + 1);
  auto l = lease::borrow(keep.back());
  std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
  return l;
}

// Reads until EOF or an error; `got` gets the text, `status` the last status. Reads go
// through the state (a stream handle closes its state when it goes).
template <class State>
task<void> read_all(State& s, std::string* got, io::result<std::size_t>* status,
                    std::size_t chunk = 4096) {
  bytes buf(chunk);
  for (;;) {
    auto c = co_await s.read(lease::borrow(buf), {});
    *status = c.status;
    if (!c.status || *c.status == 0)
      break;
    got->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

template <class State>
task<void> write_one(State& s, std::string_view text, io::write_option o,
                     io::result<std::size_t>* r) {
  std::vector<bytes> keep;
  auto c = co_await s.write(text_lease(text, keep), {}, o);
  *r = c.status;
}

std::uint32_t total(const sim::legacy::stream::option_counts& w) {
  return w.none + w.flush + w.flush_and_shutdown_write;
}

task<void> flush_then_shutdown(duo& d, std::string* got, io::result<std::size_t>* eof,
                               io::result<std::size_t>* w1, io::result<std::size_t>* w2,
                               sim::legacy::stream::option_counts* mid) {
  co_await write_one(d.client->state, "first ", io::write_option::flush, w1);
  *mid = d.client->state.transport().write_options();
  co_await write_one(d.client->state, "last", io::write_option::flush_and_shutdown_write, w2);
  co_await read_all(d.server->state, got, eof);
}

} // namespace

TEST_CASE("tls stream: flush reaches the transport; the shutdown write sends its record, "
          "close_notify and the FIN in one transport write") {
  duo d;
  REQUIRE(connect(d));
  auto& ct = d.client->state.transport();
  const auto before = ct.write_options();
  std::string got;
  io::result<std::size_t> eof, w1, w2;
  sim::legacy::stream::option_counts mid{};
  REQUIRE(d.run(flush_then_shutdown(d, &got, &eof, &w1, &w2, &mid)));
  CHECK(w1.has_value() && *w1 == 6u);
  CHECK(w2.has_value() && *w2 == 4u);
  CHECK_EQ(mid.flush, before.flush + 1); // the flushed write's transport write said so
  const auto after = ct.write_options();
  CHECK_EQ(after.flush_and_shutdown_write, 1u);
  CHECK_EQ(total(after), total(mid) + 1); // the record and close_notify in one write
  CHECK_EQ(got, "first last");
  CHECK(eof.has_value() && *eof == 0u); // close_notify: EOF, not a truncation
  CHECK(d.server->conn.read_closed());
}

namespace {

// A transport whose writes wait at a gate while it is held: a busy transport (a simulated
// stream accepts every write at once). A held write ends with canceled when its token is
// canceled (as a TCP write held by a zero window does).
struct gate {
  bool hold = false;
  sim::world* defer = nullptr;    // when set, every write completes a microsecond later
  sim::world* world = nullptr;    // completes canceled writes
  std::uint32_t hold_after = ~0u; // writes after this many are held
  std::coroutine_handle<> waiting{};
  std::uint32_t writes = 0;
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
  sim::legacy::stream s;
  gate* g = nullptr;
  auto read(lease l, io::cancel_token t = {}) { return s.read(std::move(l), t); }
  static task<io::completion<std::size_t>> gated_write(gated_stream* self, lease l,
                                                       io::cancel_token t, io::write_option o) {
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
    co_return co_await self->s.write(std::move(l), t, o);
  }
  tls::detail::task_op<io::completion<std::size_t>>
  write(lease l, io::cancel_token t = {}, io::write_option o = io::write_option::none) {
    return tls::detail::task_op<io::completion<std::size_t>>(gated_write(this, std::move(l), t, o));
  }
  io::result<void> shutdown_write() { return s.shutdown_write(); }
  void close() { s.close(); }
};
static_assert(io::byte_stream<gated_stream>);

struct gated_duo {
  explicit gated_duo(std::string_view name = "server.test", sim::legacy::stream_config c = {})
      : w(5), b(w) {
    g.world = &w;
    keys.server_name = name;
    auto [x, y] = sim::legacy::make_stream_pair(b, c);
    client = std::make_unique<rig::side<rig::client_t, gated_stream>>(
        keys.client_config(), gated_stream{std::move(x), &g});
    server = std::make_unique<rig::side<rig::server_t, sim::legacy::stream>>(keys.server_config(),
                                                                             std::move(y));
  }
  ~gated_duo() {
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
  std::unique_ptr<rig::side<rig::client_t, gated_stream>> client;
  std::unique_ptr<rig::side<rig::server_t, sim::legacy::stream>> server;
};

task<void> gated_handshake(gated_duo& d, io::result<void>* rc, io::result<void>* rs) {
  co_await when_all(handshake_one(d.client->state, rc), handshake_one(d.server->state, rs));
}

// "a" goes to the transport at once and waits at the gate; "b", "c" and "d" are written
// meanwhile (the last with flush_and_shutdown_write, which waits for the transport).
task<void> burst_writer(gated_duo& d, io::result<std::size_t>* last) {
  io::result<std::size_t> r;
  co_await write_one(d.client->state, "a", io::write_option::none, &r);
  co_await write_one(d.client->state, "b", io::write_option::none, &r);
  co_await write_one(d.client->state, "c", io::write_option::none, &r);
  co_await write_one(d.client->state, "d", io::write_option::flush_and_shutdown_write, last);
}

task<void> burst_reader(gated_duo& d, std::uint32_t* held_writes, std::string* got,
                        io::result<std::size_t>* eof) {
  *held_writes = d.g.writes; // what reached the transport while the gate was held
  d.g.release();
  co_await read_all(d.server->state, got, eof);
}

task<void> burst(gated_duo& d, io::result<std::size_t>* last, std::uint32_t* held, std::string* got,
                 io::result<std::size_t>* eof) {
  co_await when_all(burst_writer(d, last), burst_reader(d, held, got, eof));
}

task<void> flush_writer(gated_duo& d, io::result<std::size_t>* r, bool* done) {
  co_await write_one(d.client->state, "flushed", io::write_option::flush, r);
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

task<void> flush_held(gated_duo& d, io::result<std::size_t>* r, bool* done_while_held,
                      std::string* got) {
  bool done = false;
  co_await when_all(flush_writer(d, r, &done), flush_releaser(d, &done, done_while_held, got));
}

} // namespace

TEST_CASE("tls stream: a flush write completes only once the transport has taken it") {
  gated_duo d;
  io::result<void> rc, rs;
  REQUIRE(d.w.run(gated_handshake(d, &rc, &rs)));
  REQUIRE((rc.has_value() && rs.has_value()));
  d.g.hold = true;
  io::result<std::size_t> r;
  bool done_while_held = true;
  std::string got;
  REQUIRE(d.w.run(flush_held(d, &r, &done_while_held, &got)));
  CHECK(!done_while_held);
  CHECK(r.has_value() && *r == 7u);
  CHECK_EQ(got, "flushed");
}

TEST_CASE("tls stream: writes made while the transport is busy leave as one record") {
  gated_duo d;
  io::result<void> rc, rs;
  REQUIRE(d.w.run(gated_handshake(d, &rc, &rs)));
  REQUIRE((rc.has_value() && rs.has_value()));
  const auto writes = d.g.writes;
  const auto records = d.server->conn.stats().records_received;
  d.g.hold = true;
  io::result<std::size_t> last, eof;
  std::uint32_t held = 0;
  std::string got;
  REQUIRE(d.w.run(burst(d, &last, &held, &got, &eof)));
  CHECK(last.has_value() && *last == 1u);
  CHECK_EQ(held, writes + 1); // only "a" had gone to the transport
  CHECK_EQ(got, "abcd");
  CHECK(eof.has_value() && *eof == 0u);
  CHECK_EQ(d.g.writes, writes + 2); // "a"; then "bcd" and close_notify together
  // Records: "a", "bcd", close_notify.
  CHECK_EQ(d.server->conn.stats().records_received, records + 3);
}

namespace {

task<void> truncate_then_read(duo& d, std::string* got, io::result<std::size_t>* end) {
  io::result<std::size_t> r;
  co_await write_one(d.client->state, "partial", io::write_option::flush, &r);
  (void)d.client->state.transport().shutdown_write(); // a FIN without close_notify
  co_await read_all(d.server->state, got, end);
}

} // namespace

TEST_CASE("tls stream: the transport's EOF without close_notify is a truncation (6.1)") {
  duo d;
  REQUIRE(connect(d));
  std::string got;
  io::result<std::size_t> end;
  REQUIRE(d.run(truncate_then_read(d, &got, &end)));
  CHECK_EQ(got, "partial");
  CHECK(!end.has_value());
  CHECK(end.error() == io::error::connection_reset);
  CHECK(!d.server->state.failure().has_value()); // no alert: the transport ended
}

namespace {

// A peer that answers the ClientHello with a plaintext close_notify alert record.
task<void> close_notify_peer(sim::legacy::stream& raw) {
  std::vector<bytes> keep;
  keep.emplace_back(8);
  auto l = lease::borrow(keep.back());
  const std::byte record[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},
                              std::byte{2},  std::byte{1}, std::byte{0}};
  std::memcpy(l.append(sizeof record).data(), record, sizeof record);
  (void)co_await raw.write(std::move(l));
}

task<void> handshake_against(client_side& c, sim::legacy::stream& raw, io::result<void>* r) {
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
  auto [x, y] = sim::legacy::make_stream_pair(b, {});
  auto client = std::make_unique<client_side>(keys.client_config(), std::move(x), 16384);
  io::result<void> rc;
  REQUIRE(w.run(handshake_against(*client, y, &rc)));
  REQUIRE(!rc.has_value());
  CHECK(rc.error() == io::error::connection_reset);
  CHECK(!client->state.handshake_done());
  CHECK(!client->state.failure().has_value()); // not an alert of ours or an error alert
}

TEST_CASE("tls stream: a failed handshake is reported on both sides with its alert") {
  // The second time every transport write accepts only part: the alert's record still
  // goes out whole.
  for (const double partial : {0.0, 1.0}) {
    duo d("wrong.test", 16384, sim::legacy::stream_config{.partial_write = partial});
    io::result<void> rc, rs;
    REQUIRE(d.run(handshake_both(d, &rc, &rs)));
    REQUIRE(!rc.has_value());
    CHECK(rc.error() == io::error::connection_aborted);
    CHECK(d.client->state.failure() == tls::alert::bad_certificate);
    CHECK(!d.client->state.peer_failed());
    REQUIRE(!rs.has_value());
    CHECK(rs.error() == io::error::connection_reset);
    CHECK(d.server->state.failure() == tls::alert::bad_certificate); // the alert went out
    CHECK(d.server->state.peer_failed());
  }
}

TEST_CASE("tls stream: an alert written while the transport is busy goes out whole") {
  // The client's transport completes each write later and accepts only part of it: the
  // connection has failed by the time the first part completes, and the rest still goes.
  gated_duo d("wrong.test", sim::legacy::stream_config{.partial_write = 1.0});
  d.g.defer = &d.w;
  io::result<void> rc, rs;
  REQUIRE(d.w.run(gated_handshake(d, &rc, &rs)));
  REQUIRE(!rc.has_value());
  CHECK(d.client->state.failure() == tls::alert::bad_certificate);
  REQUIRE(!rs.has_value());
  CHECK(d.server->state.failure() == tls::alert::bad_certificate);
  CHECK(d.server->state.peer_failed());
}

namespace {

task<void> write_big(duo& d, std::size_t n, io::result<std::size_t>* r) {
  const std::string text(n, 'z');
  co_await write_one(d.client->state, text, io::write_option::flush_and_shutdown_write, r);
}

task<void> big_shutdown_write(duo& d, std::size_t n, io::result<std::size_t>* w, std::string* got,
                              io::result<std::size_t>* eof) {
  co_await when_all(write_big(d, n, w), read_all(d.server->state, got, eof));
}

} // namespace

TEST_CASE("tls stream: a shutdown write larger than `out` sends all of it before the FIN") {
  duo d("server.test", 65536); // `plain` holds it; `out` (two records) does not
  REQUIRE(connect(d));
  constexpr std::size_t n = 60000;
  io::result<std::size_t> w, eof;
  std::string got;
  REQUIRE(d.run(big_shutdown_write(d, n, &w, &got, &eof)));
  CHECK(w.has_value() && *w == n);
  CHECK_EQ(got.size(), n);
  CHECK(eof.has_value() && *eof == 0u);
  CHECK_EQ(d.client->state.transport().write_options().flush_and_shutdown_write, 1u);
}

namespace {

task<void> small_reads(duo& d, std::string* got, std::vector<std::size_t>* sizes) {
  io::result<std::size_t> r;
  co_await write_one(d.client->state, "0123456789", io::write_option::flush_and_shutdown_write, &r);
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

task<void> early_and_late(duo& d, std::vector<io::error>* errors) {
  std::vector<bytes> keep;
  auto r = co_await d.client->state.read(text_lease("", keep), {});
  errors->push_back(r.status.error());
  auto w = co_await d.client->state.write(text_lease("x", keep), {}, io::write_option::none);
  errors->push_back(w.status.error());
  errors->push_back(d.client->state.shutdown_write().error());
}

task<void> after_close(duo& d, std::vector<io::error>* errors) {
  d.client->state.close();
  std::vector<bytes> keep;
  bytes buf(16);
  auto r = co_await d.client->state.read(lease::borrow(buf), {});
  errors->push_back(r.status.error());
  auto w = co_await d.client->state.write(text_lease("x", keep), {}, io::write_option::none);
  errors->push_back(w.status.error());
}

} // namespace

TEST_CASE("tls stream: before the handshake nothing is read or written; after close neither") {
  duo d;
  std::vector<io::error> errors;
  REQUIRE(d.run(early_and_late(d, &errors)));
  CHECK((errors == std::vector<io::error>{io::error::not_connected, io::error::not_connected,
                                          io::error::not_connected}));
  REQUIRE(connect(d));
  errors.clear();
  REQUIRE(d.run(after_close(d, &errors)));
  CHECK((errors == std::vector<io::error>{io::error::closed, io::error::closed}));
}

namespace {

task<void> key_update_exchange(duo& d, std::string* got, io::result<std::size_t>* end,
                               std::uint32_t* sent_while_reading) {
  io::result<std::size_t> r;
  VTR_ASSERT(d.server->state.update_key(true).has_value());
  co_await write_one(d.server->state, "after the update", io::write_option::flush, &r);
  std::string on_client;
  bytes buf(64);
  const auto before = total(d.client->state.transport().write_options());
  auto c = co_await d.client->state.read(lease::borrow(buf), {});
  *sent_while_reading = total(d.client->state.transport().write_options()) - before;
  if (c.status)
    on_client.assign(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  // The client answered the request while reading; its data goes under its new key.
  co_await write_one(d.client->state, on_client, io::write_option::flush_and_shutdown_write, &r);
  co_await read_all(d.server->state, got, end);
}

} // namespace

TEST_CASE("tls stream: a KeyUpdate request is answered by the reading side (4.6.3)") {
  duo d;
  REQUIRE(connect(d));
  std::string got;
  io::result<std::size_t> end;
  std::uint32_t sent_while_reading = 0;
  REQUIRE(d.run(key_update_exchange(d, &got, &end, &sent_while_reading)));
  CHECK_EQ(sent_while_reading, 1u); // the answer left before the client wrote anything
  CHECK_EQ(got, "after the update");
  CHECK(end.has_value() && *end == 0u);
  CHECK_EQ(d.server->conn.stats().key_updates_sent, 1u);
  CHECK_EQ(d.client->conn.stats().key_updates_received, 1u);
  CHECK_EQ(d.client->conn.stats().key_updates_sent, 1u);
  CHECK_EQ(d.server->conn.stats().key_updates_received, 1u);
}

// --- Cancellation while waiting for room in `out` (review P10T-1) ---------------------------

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
  io::result<std::size_t> status;
  io::result<void> hs;
};

// The server asks for 1400 KeyUpdates; the client's transport takes nothing, so its
// answers (26 bytes each) fill `out` and its read waits for room.
task<void> ku_flood(gated_duo& d, cancel_probe* p) {
  for (int i = 0; i < 1400; ++i)
    for (int tries = 0; !d.server->state.update_key(true) && tries < 1000; ++tries)
      co_await sim_sleep(d.w, 10);
  p->sent = true;
}

task<void> canceled_reader(gated_duo& d, cancel_probe* p) {
  bytes buf(64);
  auto c = co_await d.client->state.read(lease::borrow(buf), p->src.token());
  p->status = c.status;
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

task<void> flood_and_cancel(gated_duo& d, cancel_probe* p) {
  co_await when_all(ku_flood(d, p), canceled_reader(d, p), canceler(d, p, &p->sent));
}

task<void> canceled_handshake(gated_duo& d, cancel_probe* p) {
  p->hs = co_await d.client->state.handshake(p->src.token());
  p->done = true;
}

task<void> server_handshake(gated_duo& d, io::result<void>* r) {
  *r = co_await d.server->state.handshake();
}

task<void> handshake_and_cancel(gated_duo& d, cancel_probe* p, io::result<void>* rs,
                                const bool* ready) {
  co_await when_all(canceled_handshake(d, p), server_handshake(d, rs), canceler(d, p, ready));
}

task<void> watch_failure(gated_duo& d, bool* failed) {
  while (!d.client->state.failure().has_value())
    co_await sim_sleep(d.w, 100);
  *failed = true;
}

task<void> fail_and_cancel(gated_duo& d, cancel_probe* p, io::result<void>* rs, bool* failed) {
  co_await when_all(watch_failure(d, failed), handshake_and_cancel(d, p, rs, failed));
}

} // namespace

TEST_CASE("tls stream: a read waiting for room in `out` observes its cancel token") {
  gated_duo d;
  io::result<void> rc, rs;
  REQUIRE(d.w.run(gated_handshake(d, &rc, &rs)));
  REQUIRE((rc.has_value() && rs.has_value()));
  d.g.hold = true;
  cancel_probe p;
  REQUIRE(d.w.run(flood_and_cancel(d, &p)));
  CHECK(p.sent);
  CHECK(p.done_after_cancel);
  REQUIRE(!p.status.has_value());
  CHECK(p.status.error() == io::error::canceled);
}

TEST_CASE("tls stream: a handshake waiting for its flight to leave observes its cancel token") {
  gated_duo d;
  d.g.hold = true; // the ClientHello waits at the gate
  cancel_probe p;
  io::result<void> rs;
  const bool ready = true;
  REQUIRE(d.w.run(handshake_and_cancel(d, &p, &rs, &ready)));
  CHECK(p.done_after_cancel);
  REQUIRE(!p.hs.has_value());
  CHECK(p.hs.error() == io::error::canceled);
}

TEST_CASE("tls stream: a failed handshake waiting for its alert to leave observes its token") {
  gated_duo d("wrong.test");
  d.g.hold_after = 1; // the ClientHello goes; the alert waits at the gate
  cancel_probe p;
  io::result<void> rs;
  bool failed = false;
  REQUIRE(d.w.run(fail_and_cancel(d, &p, &rs, &failed)));
  CHECK(d.client->state.failure() == tls::alert::bad_certificate);
  CHECK(p.done_after_cancel);
  REQUIRE(!p.hs.has_value());
  CHECK(p.hs.error() == io::error::connection_aborted);
}
