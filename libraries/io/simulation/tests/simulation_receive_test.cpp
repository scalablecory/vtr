// The simulated stream under the receive contract (io::receive_stream), with what its deliveries
// and its pipe can be like, and today's stream suite over it through io::read_by_lease.
#include <vtr/io/receive_stream.hpp>
#include <vtr/io/testing/receive_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <string_view>

using namespace vtr;
using vtr::time::microseconds;

namespace {

// Two ends of `Stream`, which is sim::stream or something over it.
template <class Stream>
struct lab {
  using stream_type = Stream;
  static constexpr vtr::time::duration settles = vtr::time::milliseconds(5);
  explicit lab(sim::stream_config how, std::uint64_t seed = 1) : world(seed), config(how) {}
  sim::world world;
  sim::io_backend devices{world};
  fixed_buffer_pool<2048, 512> pool;
  sim::stream_config config;

  task<std::pair<Stream, Stream>> connect() {
    auto [a, b] = sim::make_stream_pair(devices, config);
    co_return std::pair{Stream(std::move(a)), Stream(std::move(b))};
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> work) { return world.run(std::move(work)); }
  struct event_awaiter {
    sim::world& world;
    vtr::time::duration after;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) {
      world.after(after, [h] { h.resume(); });
    }
    void await_resume() const noexcept {}
  };
  task<void> pause(vtr::time::duration how_long) { co_await event_awaiter{world, how_long}; }
  std::size_t most_unread() const noexcept { return config.capacity; }
  std::size_t held() const noexcept { return devices.received_held(); }
};

// Deliveries whole and in small pieces; a pipe without a bound, a small and a large one.
const sim::stream_config shapes[] = {
    {},
    {.latency = microseconds(300), .max_chunk = 700, .partial_write = 0.3},
    {.max_chunk = 3, .capacity = 4096},
    {.max_chunk = 1400, .capacity = 40'000},
};

template <class Fixture>
bool passes(io::testing::report (*run_case)(Fixture&, std::string_view), const char* name) {
  bool all = true;
  for (const sim::stream_config& shape : shapes)
    for (std::uint64_t seed = 1; seed <= 3; ++seed) {
      Fixture lab(shape, seed);
      const io::testing::report said = run_case(lab, name);
      if (!said.ok()) {
        std::printf("%s: %s (line %d), pieces of %u, pipe of %u\n", name, said.expr, said.line,
                    shape.max_chunk, shape.capacity);
        all = false;
      }
    }
  return all;
}

} // namespace

TEST_CASE("sim: a stream keeps every rule of the receive contract, whatever its pieces are") {
  using fixture = lab<sim::stream>;
  for (const char* name : io::testing::receive_case_names)
    CHECK(passes<fixture>(&io::testing::run_receive_case<fixture>, name));
}

TEST_CASE("sim: the stream suite passes with read() made of wait, data and consume") {
  // Hides the stream's own read().
  using fixture = lab<io::read_by_lease<sim::stream>>;
  for (const char* name : io::testing::stream_case_names)
    CHECK(passes<fixture>(&io::testing::run_stream_case<fixture>, name));
}

TEST_CASE("sim: what was consumed is overwritten, and what was taken is not") {
  lab<sim::stream> lab({});
  const bool ran = lab.run([](auto& fixture) -> task<void> {
    auto [a, b] = co_await fixture.connect();
    co_await io::testing::receive_cases::sends(fixture, a, 0, 30);
    (void)co_await b.wait();
    const auto seen = b.data();
    CHECK_EQ(seen.size(), 30u);
    const lease kept = b.take(10);
    b.consume(10);
    CHECK(io::testing::receive_cases::is_sent(seen.first(10), 0));
    CHECK(seen[10] == std::byte{0xdd} && seen[19] == std::byte{0xdd});
    CHECK(io::testing::receive_cases::is_sent(seen.subspan(20), 20));
    a.close();
    b.close();
  }(lab));
  CHECK(ran);
}

TEST_CASE("sim: consuming or taking more than there is stops the program") {
  CHECK(testing::panics_saying("count <= first_arrived(e).size()", [] {
    lab<sim::stream> lab({});
    lab.run(io::testing::receive_cases::consumes_too_much(lab));
  }));
  CHECK(testing::panics_saying("count != 0 && count <= first_arrived(e).size()", [] {
    lab<sim::stream> lab({});
    auto [a, b] = sim::make_stream_pair(lab.devices);
    (void)b.take(1);
  }));
}
