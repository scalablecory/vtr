// What a TLS stream's reader sees by the receive contract when the peer's bytes are chosen by the
// test: the client's connection seals them, and the test sends them as it likes. Random records
// and cuts, each way that the input can end, and peers that fall silent within a record.
#include "pairs.hpp"
#include "rig.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <list>
#include <random>
#include <string>
#include <utility>
#include <vector>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/stream.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using io::arrival;
using io::testing::thrown;

namespace {

using bytes = std::vector<std::byte>;
using vtr::time::microseconds;
using vtr::time::milliseconds;

std::byte text_at(std::size_t where) noexcept {
  return static_cast<std::byte>(where * 31 + where / 251);
}
bool is_text(std::span<const std::byte> what, std::size_t from) {
  for (std::size_t i = 0; i < what.size(); ++i)
    if (what[i] != text_at(from + i))
      return false;
  return true;
}

lease filled(bytes& what) {
  lease all = lease::borrow(what);
  all.commit(static_cast<std::uint32_t>(what.size()));
  return all;
}

// Seals with the client's connection, past its stream: what was sealed is sent by the test.
struct sealer {
  rig::client_t* by = nullptr;
  bytes wire{};
  std::size_t text = 0;
  template <class Step>
  void add(Step step) {
    const std::size_t at = wire.size();
    wire.resize(at + tls::max_record);
    wire.resize(at + step(std::span(wire).subspan(at)));
  }
  void record(std::size_t size) {
    bytes what(size);
    for (std::size_t i = 0; i < size; ++i)
      what[i] = text_at(text + i);
    add([&](std::span<std::byte> out) {
      const auto done = by->write(what, out);
      VTR_ASSERT(done && done->consumed == size);
      return done->written;
    });
    text += size;
  }
  void new_key(bool ask) {
    add([&](std::span<std::byte> out) { return *by->update_key(ask, out); });
  }
  void end() {
    add([&](std::span<std::byte> out) { return *by->close(out); });
  }
};

struct lab {
  explicit lab(sim::stream_config how = {}, std::uint64_t seed = 1) : world(seed), config(how) {
    VTR_ASSERT(world.run(connects(*this)));
  }
  ~lab() { (void)world.run(rig::quiesce_all(pairs)); }
  static task<void> connects(lab& in) {
    auto [a, b] = sim::make_stream_pair(in.devices, in.config);
    auto& p = in.pairs.emplace_back(in.keys, std::move(a), std::move(b));
    const bool connected = co_await p.connects();
    VTR_ASSERT(connected);
    in.peer.by = &p.client;
  }
  sim::world world;
  sim::io_backend devices{world};
  sim::stream_config config;
  rig::credentials keys;
  std::list<rig::pair<sim::stream>> pairs;
  sealer peer;

  auto& ours() noexcept { return pairs.front().ss; }
  auto& line() noexcept { return pairs.front().cs.transport(); }
  struct pause_awaiter {
    sim::world& world;
    vtr::time::duration after;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) {
      world.after(after, [h] { h.resume(); });
    }
    void await_resume() const noexcept {}
  };
  auto pause(vtr::time::duration how_long) { return pause_awaiter{world, how_long}; }
  // What the reader holds of the transport's: all there is, when our answers to the peer are read.
  std::size_t held() {
    while (!line().data().empty())
      line().consume(line().data().size());
    return devices.received_held();
  }
  // Sends the next `n` bytes of what was sealed.
  std::size_t sent = 0;
  task<void> send(std::size_t n) {
    bytes some(peer.wire.begin() + static_cast<std::ptrdiff_t>(sent),
               peer.wire.begin() + static_cast<std::ptrdiff_t>(sent + n));
    sent += n;
    (void)co_await io::write_all(line(), filled(some), {}, io::flush);
    co_await pause(milliseconds(1));
  }
  task<void> send_all() { return send(peer.wire.size() - sent); }
};

// What a wait said or threw.
struct saw {
  arrival what = arrival::canceled;
  io::testing::caught threw{};
  bool done = false;
};
template <class Stream>
task<void> waits(Stream& in, std::size_t beyond, io::cancel_token stop, saw& out) {
  try {
    out.what = co_await in.wait(beyond, stop);
  } catch (const vtr::failure& failed) {
    out.threw = {io::testing::kind_of(failed), failed.code()};
  }
  out.done = true;
}
template <class Stream>
task<saw> waits(Stream& in, std::size_t beyond = 0) {
  saw out;
  co_await waits(in, beyond, {}, out);
  co_return out;
}

// --- A random peer and a random reader ------------------------------------------------------

struct random_numbers {
  explicit random_numbers(std::uint32_t seed) : engine(seed) {}
  std::uint32_t operator()() { return static_cast<std::uint32_t>(engine()); }
  std::mt19937 engine;
};

struct counts {
  std::uint64_t taken = 0, canceled = 0, dropped = 0, read = 0, keys = 0, full = 0;
};

task<void> sends_all(lab& on, random_numbers& dice, std::size_t piece) {
  while (on.sent < on.peer.wire.size()) {
    const std::size_t n = std::min<std::size_t>(on.peer.wire.size() - on.sent, dice() % piece + 1);
    bytes some(on.peer.wire.begin() + static_cast<std::ptrdiff_t>(on.sent),
               on.peer.wire.begin() + static_cast<std::ptrdiff_t>(on.sent + n));
    on.sent += n;
    (void)co_await io::write_all(on.line(), filled(some), {}, io::flush);
    if (dice() % 4 == 0)
      co_await on.pause(microseconds(dice() % 200));
  }
  on.line().shutdown_write();
}

task<void> reads_all(lab& on, sim::trial& rules, random_numbers& dice, counts& seen) {
  struct kept {
    lease of;
    std::size_t from;
  };
  std::vector<kept> leases;
  auto& in = on.ours();
  std::size_t at = 0;
  for (bool over = false; !over;) {
    const std::size_t before = in.data().size();
    const std::size_t beyond = dice() % 3 == 0 ? dice() % 90'000 : before;
    saw got;
    io::cancel_source stop;
    auto waiting = waits(in, beyond, stop.token(), got);
    waiting.handle().resume();
    const std::uint32_t how = dice() % 6;
    while (!got.done) {
      co_await on.pause(microseconds(dice() % 300 + 1));
      if (how == 0) {
        stop.request_cancel();
      } else if (how == 1 && !got.done) {
        waiting = {}; // its reader went
        ++seen.dropped;
        break;
      }
    }
    rules.must(got.threw.kind == thrown::none, "no failure, but {}",
               static_cast<int>(got.threw.kind));
    const auto text = in.data();
    rules.must(is_text(text, at), "the text is right at {}", at);
    rules.must(text.size() >= before, "nothing shown goes away");
    if (got.done) {
      seen.canceled += got.what == arrival::canceled;
      seen.full += got.what == arrival::full;
      rules.must((text.size() > beyond) == (got.what == arrival::data), "data says what is there");
      over = got.what == arrival::ended && text.empty();
    }
    if (!leases.empty() && dice() % 3 == 0) {
      rules.must(is_text(leases.front().of.bytes(), leases.front().from), "a lease keeps its text");
      leases.erase(leases.begin());
    }
    if (text.empty())
      continue;
    const std::size_t n = dice() % 3 == 0 ? text.size() : dice() % text.size() + 1;
    switch (dice() % 4) {
    case 0:
      leases.push_back({in.take(n), at});
      ++seen.taken;
      at += n;
      break;
    case 1: {
      bytes room(n);
      const auto done = co_await in.read(lease::borrow(room));
      rules.must(done.status.has_value() && is_text(done.buffer.bytes(), at), "read has the text");
      at += done.buffer.size();
      ++seen.read;
      break;
    }
    case 2:
      break; // looked only
    default:
      in.consume(n);
      at += n;
    }
  }
  rules.must(at == on.peer.text, "all came: {} of {}", at, on.peer.text);
  rules.must(in.received_block() == 0, "at its end a stream holds no block");
  for (const kept& k : leases)
    rules.must(is_text(k.of.bytes(), k.from), "a lease keeps its text to the end");
  leases.clear();
  rules.must(on.held() == 0, "nor anything of the transport's");
}

void any_evening(sim::trial& rules, const std::reference_wrapper<counts>& seen) {
  random_numbers dice(static_cast<std::uint32_t>(rules.seed()));
  const std::uint32_t pipe = dice() % 2 == 0 ? 0 : 4096 + dice() % 60'000;
  lab on({.latency = microseconds(dice() % 200),
          .max_chunk = dice() % 3 == 0 ? 7u : 0u,
          .capacity = pipe},
         rules.seed());
  const std::size_t largest = std::size_t{1} << (dice() % 15);
  for (int i = 0; i < 40 && on.peer.wire.size() < 150'000; ++i) {
    if (dice() % 5 == 0) {
      on.peer.new_key(dice() % 2 == 0); // a record without text, too
      ++seen.get().keys;
    } else {
      on.peer.record(dice() % largest + 1);
    }
  }
  on.peer.end();
  const std::size_t piece = std::size_t{1} << (dice() % 17);
  random_numbers others(dice());
  // (A task a statement: the world ends the run when both are over.)
  auto both = [](lab& in, sim::trial& r, random_numbers& a, random_numbers& b, std::size_t cut,
                 counts& c) -> task<void> {
    co_await when_all(sends_all(in, a, cut), reads_all(in, r, b, c));
  };
  const bool ended = on.world.run(both(on, rules, others, dice, piece, seen.get()));
  rules.must(ended, "the reader comes to the end");
}

} // namespace

TEST_CASE("tls stream: whatever the records, the cuts and the reader are, the text is right") {
  counts seen;
  CHECK(sim::search(400, any_evening, std::ref(seen)));
  CHECK(seen.taken > 100 && seen.canceled > 20 && seen.dropped > 20 && seen.read > 100);
  CHECK(seen.keys > 100 && seen.full > 20);
}

// --- Each end of the input ------------------------------------------------------------------

namespace {

enum class ends { cut_in_record, cut_between, wrong_tag, refused_header, notified };

struct end_seen {
  saw first, second, later;
  std::size_t left = 0, after = 0;
  bool right = false;
};

// 300 bytes of text are unread when the input ends; then they are consumed.
task<void> input_ends(lab& on, ends how, end_seen& out) {
  auto& in = on.ours();
  on.peer.record(300);
  co_await on.send_all();
  out.first = co_await waits(in);
  if (how == ends::notified)
    on.peer.end();
  else if (how != ends::cut_between)
    on.peer.record(1000);
  if (how == ends::cut_in_record)
    on.peer.wire.resize(on.sent + 700);
  if (how == ends::wrong_tag)
    on.peer.wire.back() ^= std::byte{1};
  if (how == ends::refused_header)
    on.peer.wire[on.sent + 3] = std::byte{0x50};
  co_await on.send_all();
  on.line().shutdown_write();
  co_await on.pause(milliseconds(1));
  out.second = co_await waits(in, 300);
  out.left = in.data().size();
  out.right = is_text(in.data(), 0);
  in.consume(in.data().size());
  out.later = co_await waits(in);
  out.after = in.data().size();
}

} // namespace

TEST_CASE("tls stream: what was shown stays to be read however the input ends behind it") {
  for (const ends how : {ends::cut_in_record, ends::cut_between, ends::wrong_tag,
                         ends::refused_header, ends::notified}) {
    lab on;
    end_seen out;
    REQUIRE(on.world.run(input_ends(on, how, out)));
    CHECK(out.first.what == arrival::data);
    CHECK_EQ(out.left, 300u); // and nothing of the record that was not whole, or not the peer's
    CHECK(out.right);
    CHECK_EQ(out.after, 0u);
    CHECK_EQ(on.ours().received_block(), 0u);
    if (how != ends::refused_header) // whose rest stays below until the stream is closed
      CHECK_EQ(on.held(), 0u);
    for (const saw& s : {out.second, out.later}) {
      if (how == ends::notified) {
        CHECK(s.threw.kind == thrown::none && s.what == arrival::ended);
      } else if (how == ends::cut_in_record || how == ends::cut_between) {
        CHECK(s.threw.kind == thrown::connection_failure);
        CHECK(s.threw.code == vtr::errc::connection_reset);
      } else {
        CHECK(s.threw.kind != thrown::none);
      }
    }
    if (how == ends::wrong_tag)
      CHECK(on.ours().failure() == tls::alert::bad_record_mac);
    if (how == ends::refused_header)
      CHECK(on.ours().failure() == tls::alert::record_overflow);
  }
}

namespace {

task<void> closes_with_text(lab& on, std::size_t& shown, bool& right) {
  auto handle = on.ours().handle();
  on.peer.record(500);
  on.peer.record(500);
  co_await on.send_all();
  (void)co_await waits(on.ours(), 700);
  lease part = handle.take(200);
  on.peer.record(5000);
  co_await on.send(2500); // in two pieces, which stay below: nobody asks for them
  co_await on.send_all();
  handle.close();
  shown = handle.data().size();
  right = is_text(part.bytes(), 0);
}

} // namespace

TEST_CASE("tls stream: closing it gives back what it held, and a taken part stays") {
  lab on;
  std::size_t shown = 1;
  bool right = false;
  REQUIRE(on.world.run(closes_with_text(on, shown, right)));
  CHECK_EQ(shown, 0u);
  CHECK(right);
  CHECK_EQ(on.ours().received_block(), 0u);
  CHECK_EQ(on.held(), 0u);
}

namespace {

// The wait ends within a record, by its token or because its reader went; the rest comes then.
task<void> stops_within(lab& on, bool by_token, std::size_t& held, saw& first, saw& then,
                        bool& right) {
  auto& in = on.ours();
  on.peer.record(2000);
  io::cancel_source stop;
  {
    auto waiting = waits(in, 0, stop.token(), first);
    waiting.handle().resume();
    co_await on.send(900);
    held = on.held();
    if (by_token)
      stop.request_cancel();
    co_await on.pause(milliseconds(1));
  }
  co_await on.send_all();
  then = co_await waits(in, 1999);
  right = is_text(in.data(), 0) && in.data().size() == 2000;
}

} // namespace

TEST_CASE("tls stream: a wait that ends within a record loses nothing of it") {
  for (const bool by_token : {true, false}) {
    lab on;
    std::size_t held = 1;
    saw first, then;
    bool right = false;
    REQUIRE(on.world.run(stops_within(on, by_token, held, first, then, right)));
    CHECK_EQ(held, 0u); // of the transport's, while it waited
    CHECK_EQ(first.done, by_token);
    CHECK(first.what == arrival::canceled);
    CHECK(then.what == arrival::data);
    CHECK(right);
  }
}

namespace {

task<void> leaves_a_little(lab& on, std::size_t& looking, std::size_t& waiting, bool& right) {
  auto& in = on.ours();
  on.peer.record(16'000);
  saw first, second;
  co_await on.send(9000);
  auto one = waits(in, 0, {}, first);
  one.handle().resume();
  co_await on.send_all();
  VTR_ASSERT(first.done);
  in.consume(15'900);
  looking = in.received_block();
  io::cancel_source stop;
  auto more = waits(in, 100, stop.token(), second);
  more.handle().resume();
  waiting = in.received_block();
  stop.request_cancel();
  co_await on.pause(milliseconds(1));
  right = second.done && in.data().size() == 100 && is_text(in.data(), 15'900);
}

} // namespace

TEST_CASE("tls stream: who waits with a little text has no large block for it") {
  lab on;
  std::size_t looking = 0, waiting = 0;
  bool right = false;
  REQUIRE(on.world.run(leaves_a_little(on, looking, waiting, right)));
  CHECK(looking >= 16'000); // nothing moves while the reader looks
  CHECK(waiting <= 512);
  CHECK(right);
}

// --- Silent peers of the native stack -------------------------------------------------------

namespace {

using tcp_pair = rig::pair<net::tcp_stream>;

task<void> accepts(net::tcp_listener& at, net::tcp_stream& out) {
  auto s = co_await at.accept();
  VTR_ASSERT(s.has_value());
  out = std::move(*s);
}
task<void> dials(net::stack& from, io::ipv4_endpoint to, net::tcp_stream& out) {
  auto s = co_await from.tcp_connect(to);
  VTR_ASSERT(s.has_value());
  out = std::move(*s);
}

struct silence {
  std::size_t posted = 0, held = 0, blocks = 0; // the stack's receive buffers, before and during
  bool served = false;
};

task<void> reads_on(tcp_pair& p, io::cancel_token stop, saw& out) {
  return waits(p.ss, 0, stop, out);
}

task<void> many_silent(net::testing::sim_network& on, rig::credentials& keys,
                       std::list<tcp_pair>& pairs, std::size_t peers, silence& out) {
  auto at = on.hosts[1]->net.tcp_listen(443);
  for (std::size_t i = 0; i <= peers; ++i) {
    net::tcp_stream a, b;
    co_await when_all(accepts(at, b), dials(on.hosts[0]->net, {net::testing::addr(2), 443}, a));
    auto& p = pairs.emplace_back(keys, std::move(a), std::move(b));
    const bool connected = co_await p.connects();
    VTR_ASSERT(connected);
  }
  co_await on.ex.sleep_for(milliseconds(100));
  auto& host = *on.hosts[1];
  out.posted = host.rx.in_use() + host.tcp.rx.in_use();
  io::cancel_source stop;
  std::list<saw> said;
  std::vector<task<void>> readers;
  std::size_t left = peers;
  for (tcp_pair& p : pairs) {
    readers.push_back(reads_on(p, stop.token(), said.emplace_back()));
    readers.back().handle().resume();
    sealer peer{&p.client};
    peer.record(4000);
    const bool silent = left != 0;
    left -= silent ? 1 : 0;
    peer.wire.resize(silent ? 2000 : peer.wire.size());
    (void)co_await io::write_all(p.cs.transport(), filled(peer.wire), {}, io::flush);
    co_await on.ex.sleep_for(milliseconds(10));
  }
  co_await on.ex.sleep_for(milliseconds(100));
  tcp_pair& last = pairs.back();
  out.served = said.back().done && said.back().what == arrival::data &&
               is_text(last.ss.data(), 0) && !last.ss.data().empty();
  last.ss.consume(last.ss.data().size());
  out.held = host.rx.in_use() + host.tcp.rx.in_use();
  for (const tcp_pair& p : pairs)
    out.blocks += p.ss.received_block();
  stop.request_cancel();
  co_await on.ex.sleep_for(milliseconds(10));
  for (const saw& s : said)
    VTR_ASSERT(s.done);
  co_await rig::quiesce_all(pairs);
}

} // namespace

namespace {

// A TCP connection of the two hosts.
task<void> meet(net::testing::sim_network& on, net::tcp_stream& a, net::tcp_stream& b) {
  auto at = on.hosts[1]->net.tcp_listen(443);
  co_await when_all(accepts(at, b), dials(on.hosts[0]->net, {net::testing::addr(2), 443}, a));
}

// Reads `from` until it ends, the bytes into `got`.
task<void> hears(net::tcp_stream& from, bytes& got, saw& last) {
  do {
    last = co_await waits(from);
    while (!from.data().empty()) {
      got.insert(got.end(), from.data().begin(), from.data().end());
      from.consume(from.data().size());
    }
  } while (last.what == arrival::data && last.threw.kind == thrown::none);
}

// A client whose first record is too long by its header, with 100 bytes of it behind that.
task<void> refused(net::testing::sim_network& on, rig::credentials& keys, bytes& got, saw& last) {
  net::tcp_stream a, b;
  co_await meet(on, a, b);
  {
    rig::side<rig::server_t, net::tcp_stream> server(keys.server_config(), std::move(b));
    bytes record(105);
    record[0] = std::byte{22};
    record[1] = record[2] = std::byte{3};
    record[3] = std::byte{0x50};
    (void)co_await io::write_all(a, filled(record), {}, io::flush);
    bool failed = false;
    try {
      (void)co_await server.state.handshake();
    } catch (const vtr::failure&) {
      failed = true;
    }
    VTR_ASSERT(failed);
    server.state.close();
    co_await server.state.quiesce();
  }
  co_await hears(a, got, last);
}

// The client reads the answer and closes; the server's close_notify came with it.
task<void> leaves_when_served(net::testing::sim_network& on, rig::credentials& keys,
                              std::size_t& read, saw& last) {
  net::tcp_stream a, b;
  co_await meet(on, a, b);
  tcp_pair p(keys, std::move(a), std::move(b));
  const bool connected = co_await p.connects();
  VTR_ASSERT(connected);
  bytes answer(1000, std::byte{7});
  (void)co_await p.ss.write(filled(answer), {}, io::flush | io::end);
  co_await on.ex.sleep_for(milliseconds(100));
  (void)co_await waits(p.cs);
  read = p.cs.data().size();
  p.cs.consume(read);
  p.cs.close();
  bytes none;
  co_await hears(p.ss.transport(), none, last);
  p.ss.close();
  co_await p.cs.quiesce();
  co_await p.ss.quiesce();
}

} // namespace

TEST_CASE("tls stream: a refused peer gets the alert and an orderly end, whatever it sent behind") {
  rig::credentials keys;
  net::testing::sim_network on(1);
  on.add_host(1);
  on.add_host(2);
  bytes got;
  saw last;
  REQUIRE(on.run(refused(on, keys, got, last)));
  REQUIRE(got.size() == 7u);
  CHECK(got[0] == std::byte{21} && got[5] == std::byte{2} && got[6] == std::byte{22});
  CHECK(last.threw.kind == thrown::none);
  CHECK(last.what == arrival::ended); // a FIN, not a reset
}

TEST_CASE("tls stream: who closes before it read the peer's close_notify resets nothing") {
  rig::credentials keys;
  net::testing::sim_network on(1);
  on.add_host(1);
  on.add_host(2);
  std::size_t read = 0;
  saw last;
  REQUIRE(on.run(leaves_when_served(on, keys, read, last)));
  CHECK_EQ(read, 1000u);
  CHECK(last.threw.kind == thrown::none);
  CHECK(last.what == arrival::ended);
}

TEST_CASE("tls stream: a hundred peers that fall silent within a record hold no buffer of the "
          "network's, and the next is served") {
  constexpr std::size_t peers = 100;
  rig::credentials keys;
  std::list<tcp_pair> pairs;
  net::testing::sim_network on(1, {}, {.connections = peers + 8});
  on.add_host(1);
  on.add_host(2);
  silence out;
  REQUIRE(on.run(many_silent(on, keys, pairs, peers, out)));
  CHECK(out.served);
  CHECK_EQ(out.held, out.posted);
  CHECK(out.blocks >= peers * 2000 && out.blocks <= peers * 6144);
}
