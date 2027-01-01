// The simulated byte stream with a bound on what lies between its ends
// (stream_config::capacity) and with a cable that is pulled out (sim::cable).
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/testing/write_level_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

using namespace vtr;
using vtr::time::milliseconds;

namespace {

// A world, its devices and a pool, in the shape that the contract suite takes, too.
struct lab {
  using stream_type = sim::stream;
  explicit lab(sim::stream_config how = {}, std::uint64_t seed = 1) : world(seed), config(how) {}
  sim::world world;
  sim::io_backend devices{world};
  fixed_buffer_pool<2048, 512> pool;
  sim::stream_config config;

  task<std::pair<sim::stream, sim::stream>> connect() {
    co_return sim::make_stream_pair(devices, config);
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> work) { return world.run(std::move(work)); }
  // Runs what is due in the next 10 ms.
  void pass() {
    const auto end = world.now() + milliseconds(10);
    while (world.now() < end)
      world.wait(end);
  }
  lease holding(std::string_view text) {
    lease out = pool.try_acquire();
    std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    return out;
  }
};

// For the write levels' contract: what was sent is an event to come, its arrival.
struct level_lab : lab {
  using lab::lab;
  std::uint64_t told(sim::stream&, sim::stream&) { return world.pending_events(); }
};

// The same, but nothing that was sent is ever seen: to the suite, a flush that waits.
struct late_lab : lab {
  using lab::lab;
  static std::uint64_t told(sim::stream&, sim::stream&) { return 0; }
};

// What became of one operation: "waits", a count of bytes, "canceled" or what was thrown.
struct outcome {
  std::string text = "waits";
  std::string got; // a read's bytes
};

task<void> put(sim::stream& to, lease data, outcome& out, io::cancel_token stop = {},
               io::write_mode mode = io::write) {
  try {
    const auto done = co_await to.write(std::move(data), stop, mode);
    out.text = done.status ? std::to_string(*done.status) : "canceled";
  } catch (const vtr::failure& e) {
    out.text = e.what();
  }
}
task<void> put_owned(sim::stream& to, lease data, outcome& out, io::write_mode mode) {
  const auto done = co_await to.write_owned(std::move(data), {}, mode);
  out.text = done.status ? std::to_string(*done.status) : "canceled";
}
// Reads at most `most` bytes.
task<void> take(sim::stream& from, lab& all, std::uint32_t most, outcome& out) {
  try {
    std::byte room[64];
    const auto done = co_await from.read(lease::borrow(std::span(room).first(most)));
    out.text = std::to_string(*done.status);
    const auto bytes = done.buffer.bytes();
    out.got.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  } catch (const vtr::failure& e) {
    out.text = e.what();
  }
  (void)all;
}

} // namespace

TEST_CASE("sim pipe: the stream contract holds with a bound on what is under way") {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    lab all({.max_chunk = 700, .partial_write = 0.3, .capacity = 1500}, seed);
    const auto result = io::testing::run_stream_contract(all);
    if (!result.ok())
      std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                   result.suite_case ? result.suite_case : "?", result.expr, result.line);
    CHECK(result.ok());
  }
}

TEST_CASE("sim pipe: the write levels' contract holds, with io::more held and without") {
  static constexpr io::testing::later_case goes[] = {{"more_is_held", "holds_more is off"}};
  const sim::stream_config held{.holds_more = true}, bounded{.capacity = 9, .holds_more = true};
  for (const sim::stream_config& how : {sim::stream_config{}, held, bounded}) {
    level_lab all(how);
    const std::span<const io::testing::later_case> later(goes, how.holds_more ? 0 : 1);
    const auto result = io::testing::run_write_level_contract(all, later);
    if (!result.ok())
      std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                   result.suite_case ? result.suite_case : "?", result.expr, result.line);
    CHECK(result.ok());
  }
}

TEST_CASE("sim pipe: the levels' contract refuses a list of later cases that is out of date") {
  const auto says = [](std::string_view name) {
    const io::testing::later_case later[] = {{name, "a step"}};
    level_lab all({.holds_more = true});
    return std::string(io::testing::run_write_level_contract(all, later).expr);
  };
  CHECK_EQ(says("more_is_held"), "holds now: take it out of the list of later cases");
  CHECK_EQ(says("more_is_herd"), "names a case that the suite does not have");
}

TEST_CASE("sim pipe: the levels' contract refuses a flush that is not seen before it returns") {
  static constexpr io::testing::later_case known[] = {{"flush_is_now", "a step"}};
  for (const bool listed : {false, true}) {
    late_lab all({.holds_more = true});
    const std::span<const io::testing::later_case> later(known, listed ? 1 : 0);
    const auto result = io::testing::run_write_level_contract(all, later);
    CHECK_EQ(result.ok(), listed);
    if (!listed)
      CHECK_EQ(std::string(result.expr), "the flush left something for a later turn");
  }
}

TEST_CASE("sim pipe: bytes written with io::more wait for what redeems them, or for a full pipe") {
  for (const io::write_mode redeems :
       {io::write_mode(io::write), io::write_mode(io::flush), io::more | io::end}) {
    lab all({.holds_more = true});
    auto [a, b] = sim::make_stream_pair(all.devices, all.config);
    outcome sent, read;
    start_detached(put(a, all.holding("first, "), sent, {}, io::more));
    CHECK_EQ(sent.text, "7");
    start_detached(take(b, all, 64, read));
    all.pass();
    CHECK_EQ(read.text, "waits");
    CHECK_EQ(all.world.who_waits(),
             "  what 7 bytes written with io::more promise on stream 1, since 0.000000 s\n"
             "  read on stream 2, since 0.000000 s\n");
    start_detached(put(a, all.holding("second"), sent, {}, redeems));
    all.pass();
    CHECK_EQ(all.world.who_waits(), std::string());
    std::string got = read.got;
    if (got == "first, ") { // it came in an arrival of its own
      start_detached(take(b, all, 64, read));
      got += read.got;
    }
    CHECK_EQ(got, "first, second");
  }
  lab all({.capacity = 4, .holds_more = true});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome sent, waiting, read;
  start_detached(put(a, all.holding("0123"), sent, {}, io::more));
  start_detached(take(b, all, 64, read));
  all.pass();
  CHECK_EQ(read.text, "waits");
  start_detached(put(a, all.holding("45"), waiting, {}, io::more));
  CHECK_EQ(waiting.text, "waits");
  all.pass();
  CHECK_EQ(read.got, "0123"); // the writer waits for this room, so it does not wait for more
  all.pass();
  CHECK_EQ(waiting.text, "2");
  a.shutdown_write();
}

TEST_CASE("sim pipe: a writer of a whole buffer gets on through a full pipe that holds") {
  lab all({.capacity = 4, .holds_more = true});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome written, read;
  start_detached(put_owned(a, all.holding("0123456789"), written, io::more));
  for (const char* const expected : {"0123", "4567"}) {
    all.pass();
    start_detached(take(b, all, 64, read));
    CHECK_EQ(read.got, expected);
  }
  all.pass();
  CHECK_EQ(written.text, "10");
  outcome last;
  start_detached(take(b, all, 64, last));
  all.pass();
  CHECK_EQ(last.text, "waits"); // the last two are held
  a.shutdown_write();
  all.pass();
  CHECK_EQ(last.got, "89");
}

TEST_CASE("sim pipe: what fills the pipe again goes when another writer waits behind it") {
  lab all({.capacity = 4, .holds_more = true});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome sent, behind, read;
  start_detached(put(a, all.holding("0123"), sent));
  start_detached(put(a, all.holding("4567"), sent, {}, io::more));
  start_detached(put(a, all.holding("89"), behind));
  for (const char* const expected : {"0123", "4567", "89"}) {
    all.pass();
    start_detached(take(b, all, 64, read));
    CHECK_EQ(read.got, expected);
  }
  CHECK_EQ(behind.text, "2");
}

TEST_CASE("sim pipe: an abort drops what is held") {
  lab all({.holds_more = true});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome sent, read;
  start_detached(put(a, all.holding("secret"), sent, {}, io::more));
  a.abort();
  all.pass();
  start_detached(take(b, all, 64, read));
  CHECK_EQ(read.text, "connection reset");
}

TEST_CASE("sim pipe: a stream destroyed with a promise open, or closed, says how many bytes and "
          "what to do") {
  enum class goes { destroyed, assigned_over, closed };
  for (const goes how : {goes::destroyed, goes::assigned_over, goes::closed}) {
    const auto [died, text] = testing::panics_with([how] {
      lab all;
      outcome sent;
      auto [a, b] = sim::make_stream_pair(all.devices);
      start_detached(put(a, all.holding("head"), sent, {}, io::more));
      start_detached(put(a, all.holding("body"), sent, {}, io::more));
      if (how == goes::assigned_over)
        a = sim::stream();
      if (how == goes::closed) {
        a.close();
        std::_Exit(0); // no panic: the destructor must not make up for it
      }
    });
    CHECK(died);
    CHECK(text.find("stream 1 was closed after 8 bytes written with io::more and no write "
                    "without it: end with io::write, io::flush, io::end or shutdown_write(); who "
                    "stops on purpose calls abort()") != std::string::npos);
  }
}

// Writes with io::more, then goes in one of the ways that owe nothing.
enum class way { redeemed, ended, shut, waiting, aborted, peer_closed, peer_aborted, stopped };
void leave(way how) {
  lab all;
  outcome sent, later;
  auto [a, b] = sim::make_stream_pair(all.devices, {.capacity = 8});
  start_detached(put(a, all.holding("head"), sent, {}, io::more));
  io::cancel_source stop;
  switch (how) {
  case way::redeemed:
    start_detached(put(a, all.holding("body"), later));
    break;
  case way::ended:
    start_detached(put(a, all.holding("body"), later, {}, io::more | io::end));
    break;
  case way::shut:
    a.shutdown_write();
    break;
  case way::waiting: // the second one still waits for room when the stream is closed
    start_detached(put(a, all.holding("full"), later, {}, io::more));
    start_detached(put(a, all.holding("body"), later));
    a.close();
    break;
  case way::aborted:
    a.abort();
    break;
  case way::peer_closed:
    b.close();
    break;
  case way::peer_aborted:
    b.abort();
    break;
  case way::stopped: // while it waits for room
    start_detached(put(a, all.holding("full"), later, {}, io::more));
    start_detached(put(a, all.holding("body"), later, stop.token()));
    stop.request_cancel();
    break;
  }
  all.pass();
}

TEST_CASE("sim pipe: a promise that was kept, or that nobody can keep, is no fault") {
  for (const way how : {way::redeemed, way::ended, way::shut, way::waiting, way::aborted,
                        way::peer_closed, way::peer_aborted, way::stopped}) {
    const auto [died, text] = testing::panics_with([how] { leave(how); });
    CHECK(!died);
    if (died)
      std::fprintf(stderr, "  way %d: %s\n", static_cast<int>(how), text.c_str());
  }
  const auto [died, text] = testing::panics_with([] { // a write that was stopped before it began
    lab all;
    outcome sent;
    auto [a, b] = sim::make_stream_pair(all.devices);
    io::cancel_source stop;
    stop.request_cancel();
    start_detached(put(a, all.holding("head"), sent, {}, io::more));
    start_detached(put(a, all.holding("body"), sent, stop.token()));
  });
  CHECK(!died);
  bool caught = false;
  try {
    lab all;
    outcome sent;
    auto [a, b] = sim::make_stream_pair(all.devices);
    start_detached(put(a, all.holding("head"), sent, {}, io::more));
    throw 1;
  } catch (int) {
    caught = true;
  }
  CHECK(caught);
}

// Closes `to` as soon as a write that redeems the promise before it has ended.
task<void> put_and_close(sim::stream& to, lease data, outcome& out) {
  co_await put(to, std::move(data), out);
  to.close();
}

TEST_CASE("sim pipe: a write refused since the peer has gone ends the promise before its end "
          "arrives") {
  for (const bool waits : {false, true}) { // is the write under way when the peer goes?
    const auto [died, text] = testing::panics_with([waits] {
      lab all({.latency = milliseconds(6), .capacity = 8});
      outcome sent, later;
      auto [a, b] = sim::make_stream_pair(all.devices, all.config);
      start_detached(put(a, all.holding(waits ? "all full" : "head"), sent, {}, io::more));
      if (waits) {
        start_detached(put_and_close(a, all.holding("body"), later));
        all.world.wait(all.world.now() + milliseconds(3));
      }
      b.close(); // heard of in 6 ms, and the bytes come to a closed end before that
      if (!waits)
        start_detached(put_and_close(a, all.holding("body"), later));
      all.pass();
      if (later.text != "connection reset")
        std::_Exit(3);
    });
    CHECK(!died);
    if (died)
      std::fprintf(stderr, "  waits %d: %s\n", waits, text.c_str());
  }
}

TEST_CASE("sim pipe: a write that was stopped does not excuse a promise made after it") {
  const auto [died, text] = testing::panics_with([] {
    lab all;
    outcome sent;
    auto [a, b] = sim::make_stream_pair(all.devices);
    io::cancel_source stop;
    stop.request_cancel();
    start_detached(put(a, all.holding("head"), sent, stop.token()));
    start_detached(put(a, all.holding("body"), sent, {}, io::more));
  });
  CHECK(died);
  CHECK(text.find("after 4 bytes") != std::string::npos);
}

TEST_CASE("sim pipe: a write that takes only a part does not redeem what came before it") {
  lab all({.capacity = 6});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome sent, read;
  start_detached(put(a, all.holding("0123"), sent, {}, io::more));
  start_detached(put(a, all.holding("4567"), sent));
  CHECK_EQ(sent.text, "2");
  CHECK_EQ(all.world.who_waits(),
           "  what 4 bytes written with io::more promise on stream 1, since 0.000000 s\n");
  all.pass();
  start_detached(take(b, all, 64, read));
  all.pass();
  start_detached(put(a, all.holding("67"), sent));
  CHECK_EQ(all.world.who_waits(), std::string());
}

TEST_CASE("sim pipe: a write takes what there is room for, and the next one waits for a read") {
  lab all({.capacity = 10});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome first, second, read;
  start_detached(put(a, all.holding("0123456789ab"), first));
  CHECK_EQ(first.text, "10");
  start_detached(put(a, all.holding("ab"), second));
  all.pass();
  CHECK_EQ(second.text, "waits");
  CHECK_EQ(all.world.who_waits(), "  write on stream 1, since 0.000000 s\n");
  start_detached(take(b, all, 1, read));
  CHECK_EQ(read.got, "0");
  all.pass();
  CHECK_EQ(second.text, "1");
  start_detached(take(b, all, 64, read));
  CHECK_EQ(read.got, "123456789a");
}

TEST_CASE("sim pipe: a write of an owned buffer ends when all of it is sent, then shuts down") {
  lab all({.capacity = 4});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  outcome written, read;
  start_detached(put_owned(a, all.holding("0123456789"), written, io::flush | io::end));
  std::string got;
  for (const char* const expected : {"0123", "4567", "89"}) {
    CHECK_EQ(written.text, got.size() < 6 ? "waits" : "10");
    all.pass();
    start_detached(take(b, all, 64, read));
    CHECK_EQ(read.got, expected);
    got += read.got;
    all.pass();
  }
  CHECK_EQ(written.text, "10");
  CHECK_EQ(a.write_modes().ended, 1u);
  start_detached(take(b, all, 64, read));
  CHECK_EQ(read.text, "0"); // the end
}

TEST_CASE("sim pipe: a write that waits can be stopped, and nothing of it is sent") {
  lab all({.capacity = 4});
  auto [a, b] = sim::make_stream_pair(all.devices, all.config);
  io::cancel_source stop;
  outcome first, second, third, read;
  start_detached(put(a, all.holding("0123"), first));
  start_detached(put(a, all.holding("stopped"), second, stop.token()));
  stop.request_cancel();
  all.pass();
  CHECK_EQ(second.text, "canceled");
  start_detached(put(a, all.holding("45"), third));
  start_detached(take(b, all, 64, read));
  all.pass();
  CHECK_EQ(third.text, "2");
  start_detached(take(b, all, 64, read));
  CHECK_EQ(read.got, "45");
  CHECK_EQ(all.devices.table().in_use(), 0u);
}

TEST_CASE("sim pipe: a write that waits fails when either end closes") {
  for (const bool ours : {true, false}) {
    lab all({.capacity = 4});
    auto [a, b] = sim::make_stream_pair(all.devices, all.config);
    outcome first, second;
    start_detached(put(a, all.holding("0123"), first));
    start_detached(put(a, all.holding("45"), second));
    all.pass();
    CHECK_EQ(second.text, "waits");
    (ours ? a : b).close();
    all.pass();
    CHECK_EQ(second.text, ours ? "closed" : "connection reset");
  }
}

TEST_CASE("sim cable: nothing arrives while it is out, and everything in its order after") {
  lab all;
  sim::cable wire(all.world);
  auto [a, b] = sim::make_stream_pair(all.devices, {.through = &wire});
  outcome sent, read, later;
  start_detached(put(a, all.holding("on its way, "), sent));
  wire.unplug();
  CHECK(!wire.plugged_in());
  all.pass();
  start_detached(put(a, all.holding("then more"), sent, {}, io::flush | io::end));
  start_detached(take(b, all, 64, read));
  all.pass();
  CHECK_EQ(read.text, "waits");
  CHECK_EQ(all.world.pending_events(), 0u); // nothing is to come while it is out
  wire.plug_in();
  all.pass();
  CHECK(wire.plugged_in());
  CHECK_EQ(read.got, "on its way, ");
  start_detached(take(b, all, 64, later));
  CHECK_EQ(later.got, "then more");
  start_detached(take(b, all, 64, later));
  CHECK_EQ(later.text, "0");
}

TEST_CASE("sim cable: what arrives in the moment that it is plugged in comes after what was held") {
  lab all;
  sim::cable wire(all.world);
  auto [a, b] = sim::make_stream_pair(all.devices, {.latency = milliseconds(1), .through = &wire});
  outcome sent, read;
  wire.unplug();
  start_detached(put(a, all.holding("first "), sent));
  all.world.wait(all.world.now() + milliseconds(1));
  all.world.after(milliseconds(1), [&] { wire.plug_in(); });
  start_detached(put(a, all.holding("second"), sent)); // arrives right after that
  all.pass();
  start_detached(take(b, all, 64, read));
  CHECK_EQ(read.got, "first second");
}

TEST_CASE("sim cable: pulled out again before anything passed, it holds what it held") {
  lab all;
  sim::cable wire(all.world);
  auto [a, b] = sim::make_stream_pair(all.devices, {.through = &wire});
  outcome sent, read;
  wire.unplug();
  start_detached(put(a, all.holding("late"), sent));
  all.pass();
  wire.plug_in();
  wire.unplug();
  all.pass();
  start_detached(take(b, all, 64, read));
  all.pass();
  CHECK_EQ(read.text, "waits");
  CHECK(!wire.plugged_in());
  wire.plug_in();
  all.pass();
  CHECK_EQ(read.got, "late");
}

TEST_CASE("sim cable: a peer that goes while it is out is found gone when it is in again") {
  lab all;
  sim::cable wire(all.world);
  auto [a, b] = sim::make_stream_pair(all.devices, {.capacity = 4, .through = &wire});
  outcome first, second, third;
  wire.unplug();
  b.close();
  start_detached(put(a, all.holding("0123"), first));
  start_detached(put(a, all.holding("45"), second));
  all.pass();
  CHECK_EQ(first.text, "4"); // to nowhere
  CHECK_EQ(second.text, "waits");
  wire.plug_in();
  all.pass();
  CHECK_EQ(second.text, "connection reset");
  start_detached(put(a, all.holding("6"), third));
  CHECK_EQ(third.text, "connection reset");
}
