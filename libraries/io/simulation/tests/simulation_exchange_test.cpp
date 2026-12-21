// The stream contract of decision 0054 against the simulator: the exchange stream natively
// (stream_exchange_contract.hpp), the byte_stream `sim::stream` through
// byte_stream_as_stream, and the byte_stream suite (stream_contract.hpp) through
// stream_as_byte_stream over the exchange stream. Then what only the simulator shows:
// flow control, an empty source, cut writes under the reader, and replay.
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/reader.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/io/testing/source_bound_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/testing/stream_exchange_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/exchange_stream.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

using namespace vtr;

namespace {

void print(const io::testing::report& rep) {
  if (!rep.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 rep.suite_case ? rep.suite_case : "?", rep.expr, rep.line);
}

// The exchange stream natively.
struct exchange_fixture {
  using stream_type = sim::exchange_stream;
  explicit exchange_fixture(sim::exchange_config config = {}, std::uint64_t seed = 1)
      : sim(seed), backend(sim), cfg(config) {}
  sim::world sim;
  sim::io_backend backend;
  fixed_buffer_pool<2048, 32> pool_a, pool_b;
  sim::exchange_config cfg;
  task<std::pair<stream_type, stream_type>> connect() {
    co_return sim::make_exchange_pair(backend, pool_a, pool_b, cfg);
  }
  std::size_t buffers_free() const noexcept { return pool_a.available() + pool_b.available(); }
  bool run(task<void> body) { return sim.run(std::move(body)); }
};

// The byte_stream sim::stream through byte_stream_as_stream.
struct adapted_fixture {
  using stream_type = io::byte_stream_as_stream<sim::stream, buffer_pool>;
  adapted_fixture() : sim(1), backend(sim) {}
  sim::world sim;
  sim::io_backend backend;
  fixed_buffer_pool<2048, 32> pool;
  task<std::pair<stream_type, stream_type>> connect() {
    auto [x, y] = sim::make_stream_pair(backend, {});
    co_return std::pair<stream_type, stream_type>{stream_type(std::move(x), pool),
                                                  stream_type(std::move(y), pool)};
  }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> body) { return sim.run(std::move(body)); }
};

// The exchange stream through stream_as_byte_stream, for the byte_stream suite.
struct bytes_fixture {
  using stream_type = io::stream_as_byte_stream<sim::exchange_stream>;
  bytes_fixture() : sim(1), backend(sim) {}
  sim::world sim;
  sim::io_backend backend;
  fixed_buffer_pool<2048, 32> pool_a, pool_b;
  fixed_buffer_pool<2048, 512> pool; // the suite's own buffers
  task<std::pair<stream_type, stream_type>> connect() {
    auto [x, y] = sim::make_exchange_pair(backend, pool_a, pool_b, {});
    co_return std::pair<stream_type, stream_type>{stream_type(std::move(x)),
                                                  stream_type(std::move(y))};
  }
  lease buffer() {
    auto taken = pool.try_acquire();
    VTR_ASSERT(!taken.empty());
    return taken;
  }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> body) { return sim.run(std::move(body)); }
};

bool exchange_case(const char* name, sim::exchange_config cfg = {}) {
  exchange_fixture fixture(cfg);
  auto rep = io::testing::run_stream_exchange_case(fixture, name);
  print(rep);
  return rep.ok();
}

template <class F>
bool panic_case(const char* name) {
  return testing::panics([name] {
    F fixture;
    (void)io::testing::run_stream_exchange_case(fixture, name);
  });
}

} // namespace

TEST_CASE(
    "sim exchange: selected source reads share release cancellation close and data drop contract") {
  sim::world world;
  sim::io_backend backend(world);
  sim::virtual_clock clock(world);
  exec::executor executor{time::clock_ref(clock)};
  struct native_fixture {
    using stream_type = sim::stream;
    sim::io_backend* backend;
    task<std::pair<stream_type, stream_type>> connect() {
      co_return sim::make_stream_pair(*backend, {});
    }
  } native{&backend};
  using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
  queue_type queue{&executor};
  io::buffer_release_signal<queue_type> signal(queue);
  using notify_type = io::testing::release_publication<decltype(signal)>;
  notifying_fixed_buffer_pool<64, 1, notify_type> pool(notify_type{&signal});
  io::waitable_buffer_source<decltype(pool), queue_type> source(pool, signal);
  io::testing::report result;
  exec::run(executor, io::testing::source_bound_contract(native, source, pool, executor, result),
            world);
  print(result);
  CHECK(result.ok());
  sim::faulty_allocator<> allocator(19);
  allocator.fail_after = 1;
  using allocator_type = alloc::allocator_ref<decltype(allocator)>;
  notifying_paged_buffer_pool<notify_type, allocator_type> paged(16384, notify_type{&signal},
                                                                 allocator_type(allocator));
  auto warm = paged.try_acquire();
  REQUIRE(warm);
  warm.reset();
  io::waitable_buffer_source<decltype(paged), queue_type> paged_source(paged, signal);
  result = {};
  exec::run(executor,
            io::testing::source_bound_contract(native, paged_source, paged, executor, result),
            world);
  print(result);
  CHECK(result.ok());
}

TEST_CASE("sim exchange: written bytes arrive intact, in buffers the reader owns") {
  CHECK(exchange_case("transfer"));
}
TEST_CASE("sim exchange: a send ring's slices with eight writes outstanding arrive in order") {
  CHECK(exchange_case("bulk"));
}
TEST_CASE("sim exchange: writes take their place at the call and complete in that order") {
  CHECK(exchange_case("issue_order"));
}
TEST_CASE("sim exchange: writes from several coroutines arrive in the order issued") {
  CHECK(exchange_case("several_writers"));
}
TEST_CASE("sim exchange: no byte of a write is read after it completed") {
  CHECK(exchange_case("untouched_after_completion"));
}
TEST_CASE("sim exchange: a shutdown write ends the output after its bytes; reading goes on") {
  CHECK(exchange_case("half_close"));
  CHECK(exchange_case("shutdown_alone"));
}
TEST_CASE("sim exchange: a canceled read loses nothing") {
  CHECK(exchange_case("cancel_read_local"));
}
TEST_CASE("sim exchange: a canceled token cancels a read and a write before they start") {
  CHECK(exchange_case("precanceled"));
  CHECK(exchange_case("cancel_queued_write"));
}
TEST_CASE("sim exchange: close ends every outstanding operation, each still awaited") {
  CHECK(exchange_case("close_ends_outstanding"));
}
TEST_CASE("sim exchange: the peer's close ends reads and refuses writes") {
  CHECK(exchange_case("peer_close"));
}
TEST_CASE("sim exchange: an abort reaches the peer as a reset after its data") {
  CHECK(exchange_case("abort_resets_peer"));
}
TEST_CASE("sim exchange: the contract holds with writes cut into random pieces") {
  for (const char* name : io::testing::stream_exchange_case_names)
    CHECK(exchange_case(name, {.max_chunk = 97, .receive_buffers = 3}));
}
TEST_CASE("sim exchange: an abandoned write, an abandoned read and a second read panic") {
  CHECK(panic_case<exchange_fixture>("abandoned_write"));
  CHECK(panic_case<exchange_fixture>("abandoned_read"));
  CHECK(panic_case<exchange_fixture>("second_read"));
}

TEST_CASE("sim exchange: the contract holds for sim::stream through byte_stream_as_stream") {
  for (const char* name : io::testing::stream_exchange_case_names) {
    adapted_fixture fixture;
    auto rep = io::testing::run_stream_exchange_case(fixture, name);
    print(rep);
    CHECK(rep.ok());
  }
  // sim::stream's writes complete at the call, so no write of it is ever outstanding to
  // abandon: async-io's adapter test shows that panic over a scripted stream.
  CHECK(panic_case<adapted_fixture>("abandoned_read"));
  CHECK(panic_case<adapted_fixture>("second_read"));
}

TEST_CASE("sim exchange: the byte_stream contract holds through stream_as_byte_stream") {
  for (const char* name : io::testing::stream_case_names) {
    bytes_fixture fixture;
    auto rep = io::testing::run_stream_case(fixture, name);
    print(rep);
    CHECK(rep.ok());
  }
}

namespace {

task<void> fill_then_wait(sim::exchange_stream& writer, std::size_t size, bool& done) {
  static_storage<16384> data;
  std::memset(data.bytes, 0x5a, sizeof data.bytes);
  (void)co_await writer.write(std::span<const std::byte>(data.bytes, size));
  done = true;
}

task<void> drain(sim::exchange_stream& reader, std::size_t size, std::size_t& got) {
  while (got < size) {
    auto in = co_await reader.read();
    got += in->size();
  }
}

task<void> write_text(sim::exchange_stream& writer, std::string_view chars, bool& done) {
  (void)co_await writer.write(io::testing::exchange_cases::text(chars));
  done = true;
}

task<void> read_text(sim::exchange_stream& reader, std::size_t size, std::string& out) {
  while (out.size() < size) {
    auto in = co_await reader.read();
    if (!in || in->empty())
      co_return;
    out.append(reinterpret_cast<const char*>(in->bytes().data()), in->size());
  }
}

// The trace hash of a bulk transfer with writes cut at random, under `seed`.
std::uint64_t cut_bulk_trace(std::uint64_t seed) {
  exchange_fixture fixture({.max_chunk = 61, .receive_buffers = 2}, seed);
  auto rep = io::testing::run_stream_exchange_case(fixture, "bulk");
  print(rep);
  return rep.ok() ? fixture.sim.trace_hash() : 0;
}

// What the reader saw of a head and its body (lines through the empty line, then the rest).
struct parsed {
  std::string head, body;
  io::reader_stats stats;
};

task<void> write_message(sim::exchange_stream& writer, std::string_view message) {
  (void)co_await writer.write(io::testing::exchange_cases::text(message),
                              io::write_option::flush_and_shutdown_write);
}

task<void> parse_message(sim::exchange_stream& from, parsed& out) {
  io::reader<sim::exchange_stream> reader(from);
  const std::size_t head =
      *co_await reader.until(io::testing::exchange_cases::text("\r\n\r\n"), 1024);
  out.head.assign(reinterpret_cast<const char*>(reader.window().data()), head);
  reader.consume(head);
  for (;;) {
    out.body.append(reinterpret_cast<const char*>(reader.window().data()), reader.window().size());
    reader.consume(reader.window().size());
    if (!*co_await reader.fill())
      break;
  }
  out.stats = reader.stats();
}

} // namespace

TEST_CASE("sim exchange: a reader that stops reading stops the writer at its queue bound") {
  exchange_fixture fixture({.receive_buffers = 2});
  auto [writer, reader] =
      sim::make_exchange_pair(fixture.backend, fixture.pool_a, fixture.pool_b, fixture.cfg);
  bool done = false;
  start_detached(fill_then_wait(writer, 16384, done));
  fixture.sim.wait(time::instant::max());
  fixture.sim.wait(time::instant::max());
  CHECK(!done);                                  // 8 buffers' worth cannot fit a queue of 2
  CHECK_EQ(fixture.pool_b.available(), 32u - 2); // only the queue's two were taken
  CHECK(writer.stats().queue_full >= 1);
  std::size_t got = 0;
  CHECK(fixture.run(drain(reader, 16384, got)));
  CHECK(done);
  CHECK_EQ(got, 16384u);
  writer.close();
  reader.close();
}

TEST_CASE("sim exchange: an empty source holds deliveries until a buffer comes back") {
  exchange_fixture fixture;
  auto [writer, reader] =
      sim::make_exchange_pair(fixture.backend, fixture.pool_a, fixture.pool_b, fixture.cfg);
  lease held[32];
  for (auto& taken : held)
    taken = fixture.pool_b.try_acquire();
  CHECK_EQ(fixture.pool_b.available(), 0u);
  bool done = false;
  start_detached(write_text(writer, "starved", done));
  for (int i = 0; i < 8; ++i)
    fixture.sim.wait(time::instant::max());
  CHECK(!done);
  CHECK(writer.stats().no_buffer >= 2); // retried a latency later, and again
  for (auto& taken : held)
    taken.reset();
  std::string got;
  CHECK(fixture.run(read_text(reader, 7, got)));
  CHECK_EQ(got, std::string("starved"));
  CHECK(done); // completed in the event that delivered its last byte
  writer.close();
  reader.close();
}

TEST_CASE("sim exchange: a run with writes cut at random replays from its seed") {
  const std::uint64_t first = cut_bulk_trace(5);
  CHECK(first != 0);
  CHECK_EQ(cut_bulk_trace(5), first);
  CHECK(cut_bulk_trace(6) != first);
}

TEST_CASE("sim exchange: the reader finds a head's end across buffers cut at random") {
  const std::string_view message = "GET / HTTP/1.1\r\nHost: a\r\nAccept: */*\r\n\r\nbody bytes";
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    exchange_fixture fixture({.max_chunk = 7, .receive_buffers = 4, .headroom = 8}, seed);
    auto [writer, reader] =
        sim::make_exchange_pair(fixture.backend, fixture.pool_a, fixture.pool_b, fixture.cfg);
    parsed out;
    start_detached(write_message(writer, message));
    CHECK(fixture.run(parse_message(reader, out)));
    CHECK_EQ(out.head, std::string(message.substr(0, message.find("\r\n\r\n") + 4)));
    CHECK_EQ(out.body, std::string("body bytes"));
    CHECK(out.stats.reads > 2);
    writer.close();
    reader.close();
  }
}

TEST_CASE("sim exchange: a config refuses a negative latency and an empty receive queue") {
  CHECK(sim::exchange_config{}.valid());
  CHECK(sim::exchange_config{.latency = time::duration::zero()}.valid());
  CHECK(!sim::exchange_config{.latency = time::microseconds(-1)}.valid());
  CHECK(!sim::exchange_config{.receive_buffers = 0}.valid());
  CHECK(sim::exchange_config{.receive_buffers = 1}.valid());
}
