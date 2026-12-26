// The simulated byte stream with a bound on what lies between its ends
// (stream_config::capacity) and with a cable that is pulled out (sim::cable).
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstring>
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

// What became of one operation: "waits", a count of bytes, "canceled" or what was thrown.
struct outcome {
  std::string text = "waits";
  std::string got; // a read's bytes
};

task<void> put(sim::stream& to, lease data, outcome& out, io::cancel_token stop = {},
               io::write_option option = io::write_option::none) {
  try {
    const auto done = co_await to.write(std::move(data), stop, option);
    out.text = done.status ? std::to_string(*done.status) : "canceled";
  } catch (const vtr::failure& e) {
    out.text = e.what();
  }
}
task<void> put_owned(sim::stream& to, lease data, outcome& out, io::write_option option) {
  const auto done = co_await to.write_owned(std::move(data), {}, option);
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
  start_detached(
      put_owned(a, all.holding("0123456789"), written, io::write_option::flush_and_shutdown_write));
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
  CHECK_EQ(a.write_options().flush_and_shutdown_write, 1u);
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
  start_detached(
      put(a, all.holding("then more"), sent, {}, io::write_option::flush_and_shutdown_write));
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
