// Optional acquire over actual executor queued continuations and selected providers.
#include <cstdlib>
#include <memory>
#include <optional>
#include <vtr/exec/executor.hpp>
#include <vtr/io/source_bound_stream.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
struct queue_policy {
  using node_type = vtr::exec::schedule_node;
  vtr::exec::executor* executor;
  void post(node_type& node) noexcept { executor->post(node); }
  void unpost(node_type& node) noexcept { (void)executor->unpost(node); }
};
using signal_type = vtr::io::buffer_release_signal<queue_policy>;
struct publication {
  signal_type* signal;
  void operator()() const noexcept { (*signal)(); }
};
struct fixture {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  queue_policy queue{&executor};
  signal_type signal{queue};
  vtr::notifying_fixed_buffer_pool<64, 1, publication> pool{publication{&signal}};
  vtr::io::waitable_buffer_source<decltype(pool), queue_policy> source{pool, signal};
};
template <class Source>
vtr::task<void> acquire(Source& source, vtr::io::cancel_token token, bool& done,
                        vtr::lease& storage, vtr::io::error& error) {
  auto got = co_await source.acquire(0, token);
  if (got)
    storage = std::move(*got);
  else
    error = got.error();
  done = true;
}
} // namespace

TEST_CASE("async-io acquire: release queues recovery without inline resumption") {
  fixture state;
  auto held = state.pool.try_acquire();
  bool done = false;
  vtr::lease storage;
  vtr::io::error error{};
  vtr::start_detached(acquire(state.source, {}, done, storage, error));
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(4), 0u);
  held.reset();
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(4), 1u);
  REQUIRE(done);
  CHECK(storage);
  CHECK_EQ(error, vtr::io::error{});
  storage.reset();
  CHECK_EQ(state.pool.available(), 1u);
}

TEST_CASE("async-io acquire: cancellation after publication leaves storage available") {
  fixture state;
  auto held = state.pool.try_acquire();
  vtr::io::cancel_source cancel;
  bool done = false;
  vtr::lease storage;
  vtr::io::error error{};
  vtr::start_detached(acquire(state.source, cancel.token(), done, storage, error));
  held.reset();
  cancel.request_cancel();
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(4), 1u);
  CHECK(done);
  CHECK_EQ(error, vtr::io::error::canceled);
  CHECK(!storage);
  CHECK_EQ(state.pool.available(), 1u);
}

TEST_CASE("async-io acquire: several waiters retry only on release publication") {
  fixture state;
  auto held = state.pool.try_acquire();
  bool first = false, second = false;
  vtr::lease one, two;
  vtr::io::error first_error{}, second_error{};
  vtr::start_detached(acquire(state.source, {}, first, one, first_error));
  vtr::start_detached(acquire(state.source, {}, second, two, second_error));
  held.reset();
  CHECK_EQ(state.executor.run_ready(4), 2u);
  CHECK(first);
  CHECK(!second);
  CHECK_EQ(state.executor.run_ready(4), 0u);
  one.reset();
  CHECK(!second);
  CHECK_EQ(state.executor.run_ready(4), 1u);
  CHECK(second);
  two.reset();
  CHECK_EQ(state.pool.available(), 1u);
}

TEST_CASE("async-io acquire: publication preceding registration is observed by epoch") {
  fixture state;
  const auto before = state.signal.epoch();
  auto held = state.pool.try_acquire();
  held.reset();
  auto changed = state.signal.changed(before, {});
  CHECK(changed.await_ready());
  CHECK(changed.await_resume());
  CHECK_EQ(state.executor.run_ready(4), 0u);
}

TEST_CASE("async-io acquire: cancellation queues terminal observation while exhausted") {
  fixture state;
  auto held = state.pool.try_acquire();
  vtr::io::cancel_source cancel;
  bool done = false;
  vtr::lease storage;
  vtr::io::error error{};
  vtr::start_detached(acquire(state.source, cancel.token(), done, storage, error));
  cancel.request_cancel();
  CHECK(!done);
  held.reset(); // release races with the queued canceled observer, before it runs
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(4), 1u);
  CHECK(done);
  CHECK_EQ(error, vtr::io::error::canceled);
  CHECK(!storage);
  CHECK_EQ(state.executor.run_ready(4), 0u);
}

TEST_CASE("async-io source bound read: successful unawaited drop releases source for reuse") {
  fixture state;
  using native = vtr::io::testing::scripted_stream<false, 128>;
  vtr::io::source_bound_stream<native, decltype(state.source)> stream(native{}, state.source);
  static_assert(vtr::io::stream<decltype(stream)>);
  stream.inner().feed("first");
  {
    auto read = stream.read();
    stream.inner().poll();
    REQUIRE(read.await_ready());
    CHECK_EQ(state.pool.available(), 0u);
  }
  CHECK_EQ(state.pool.available(), 1u);
  stream.inner().feed("next");
  auto read = stream.read();
  stream.inner().poll();
  REQUIRE(read.await_ready());
  auto result = read.await_resume();
  REQUIRE(result);
  CHECK_EQ(result->size(), 4u);
  result->reset();
  CHECK_EQ(state.pool.available(), 1u);
}

namespace {
using scripted_native = vtr::io::testing::scripted_stream<false, 128>;
using selected_stream = vtr::io::source_bound_stream<scripted_native, decltype(fixture::source)>;
vtr::task<void> observe(selected_stream& stream, bool& done, vtr::io::error& error) {
  try {
    auto read = co_await stream.read();
    if (!read)
      error = read.error();
  } catch (const vtr::failure& failure) {
    error = failure.code();
  }
  done = true;
}
} // namespace

TEST_CASE("async-io source bound read: close cancels acquire without closing shared source") {
  fixture state;
  auto held = state.pool.try_acquire();
  selected_stream stream(scripted_native{}, state.source);
  bool done = false;
  vtr::io::error error{};
  vtr::start_detached(observe(stream, done, error));
  stream.close();
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(4), 1u);
  CHECK(done);
  CHECK_EQ(error, vtr::io::error::closed);
  held.reset();
  bool acquired = false;
  vtr::lease storage;
  error = {};
  vtr::start_detached(acquire(state.source, {}, acquired, storage, error));
  CHECK(acquired);
  CHECK(storage);
}

TEST_CASE("async-io source bound read: close retains native awaiter until terminal poll") {
  fixture state;
  selected_stream stream(scripted_native{}, state.source);
  bool done = false;
  vtr::io::error error{};
  vtr::start_detached(observe(stream, done, error));
  CHECK_EQ(state.pool.available(), 0u);
  stream.close();
  CHECK(!done);
  CHECK_EQ(state.pool.available(), 0u);
  stream.inner().poll();
  CHECK(done);
  CHECK_EQ(error, vtr::io::error::closed);
  CHECK_EQ(state.pool.available(), 1u);
}

namespace {
struct refusing_allocator {
  bool* refusing;
  void* allocate(std::size_t bytes, std::size_t alignment) noexcept {
    return *refusing ? nullptr : vtr::alloc::pages::allocate(bytes, alignment);
  }
  void deallocate(void* storage, std::size_t bytes, std::size_t alignment) noexcept {
    vtr::alloc::pages::deallocate(storage, bytes, alignment);
  }
};
} // namespace

TEST_CASE("async-io acquire: paged refusal waits for explicit recovery with no live leases") {
  fixture state;
  bool refusing = true;
  using pool_type = vtr::notifying_paged_buffer_pool<publication, refusing_allocator>;
  pool_type pool(128, publication{&state.signal}, refusing_allocator{&refusing});
  vtr::io::waitable_buffer_source<pool_type, queue_policy> source(pool, state.signal);
  bool done = false;
  vtr::lease storage;
  vtr::io::error error{};
  vtr::start_detached(acquire(source, {}, done, storage, error));
  CHECK(!done);
  CHECK_EQ(pool.slabs().refusals, 1u);
  CHECK_EQ(state.executor.run_ready(8), 0u);
  pool.notify_recovery();
  CHECK_EQ(state.executor.run_ready(8), 1u);
  CHECK(!done);
  CHECK_EQ(pool.slabs().refusals, 2u);
  refusing = false;
  source.notify_recovery();
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(8), 1u);
  CHECK(done);
  REQUIRE(storage);
  storage.reset();
  CHECK_EQ(pool.stats().live_bytes, 0u);
}

TEST_CASE(
    "async-io source bound read: selected pending read frame allocations return at terminal") {
  fixture state;
  auto held = state.pool.try_acquire();
  selected_stream stream(scripted_native{}, state.source);
  const auto before = vtr::alloc::default_pool::stats();
  {
    auto read = stream.read();
    const auto issued = vtr::alloc::default_pool::stats();
#ifdef __clang__
    CHECK_EQ(issued.allocations - before.allocations, 2u);
#else
    CHECK_EQ(issued.allocations - before.allocations, 3u);
#endif
    stream.close();
    CHECK_EQ(state.executor.run_ready(4), 1u);
    REQUIRE(read.await_ready());
    bool closed = false;
    try {
      (void)read.await_resume();
    } catch (const vtr::state_conflict& failure) {
      closed = failure.code() == vtr::io::error::closed;
    }
    CHECK(closed);
  }
  const auto terminal = vtr::alloc::default_pool::stats();
  CHECK_EQ(terminal.allocations - before.allocations, terminal.frees - before.frees);
}

TEST_CASE("async-io source bound read: observation detaches stream and parent cancellation") {
  fixture state;
  std::optional<vtr::io::cancel_source> parent(std::in_place);
  auto stream = std::make_unique<selected_stream>(scripted_native{}, state.source);
  stream->inner().feed("done");
  auto read = stream->read(parent->token());
  stream->inner().poll();
  REQUIRE(read.await_ready());
  auto done = read.await_resume();
  REQUIRE(done);
  parent->reset(); // must not retain the observed operation's parent registration
  parent.reset();
  stream.reset(); // observed awaiter remains alive until the end of this test
  CHECK_EQ(done->size(), 4u);
  done->reset();
  CHECK_EQ(state.pool.available(), 1u);
}

TEST_CASE("async-io source bound read: EOF and native exceptions return acquired storage") {
  fixture state;
  {
    selected_stream stream(scripted_native{}, state.source);
    stream.inner().feed_eof();
    auto read = stream.read();
    stream.inner().poll();
    REQUIRE(read.await_ready());
    auto eof = read.await_resume();
    REQUIRE(eof);
    CHECK(eof->empty());
    CHECK_EQ(state.pool.available(), 1u);
  }
  {
    selected_stream stream(scripted_native{}, state.source);
    stream.inner().fail_reads(vtr::io::error::connection_reset);
    auto read = stream.read();
    stream.inner().poll();
    REQUIRE(read.await_ready());
    bool reset = false;
    try {
      (void)read.await_resume();
    } catch (const vtr::connection_failure& failure) {
      reset = failure.code() == vtr::io::error::connection_reset;
    }
    CHECK(reset);
    CHECK_EQ(state.pool.available(), 1u);
  }
}

TEST_CASE("async-io source bound read: pending and queued canceled operation drops panic") {
  CHECK(vtr::testing::panics([] {
    fixture state;
    auto held = state.pool.try_acquire();
    selected_stream stream(scripted_native{}, state.source);
    {
      auto read = stream.read();
    }
    std::_Exit(0); // a missing guard must not be hidden by fixture cleanup
  }));
  CHECK(vtr::testing::panics([] {
    fixture state;
    auto held = state.pool.try_acquire();
    selected_stream stream(scripted_native{}, state.source);
    {
      auto read = stream.read();
      stream.close(); // terminal acquisition is queued, not observed
    }
    std::_Exit(0);
  }));
  CHECK(vtr::testing::panics([] {
    fixture state;
    selected_stream stream(scripted_native{}, state.source);
    stream.inner().feed("data");
    {
      auto read = stream.read();
      read.await_suspend(std::noop_coroutine());
      stream.inner().poll(); // completed, but the observer has not called await_resume
    }
    std::_Exit(0);
  }));
}

namespace {
vtr::task<void> invalid_geometry(decltype(fixture::source)& source, bool& invalid) {
  try {
    (void)co_await source.acquire(source.buffer_size());
  } catch (const vtr::invalid_argument& failure) {
    invalid = failure.code() == vtr::io::error::invalid_argument;
  }
}
} // namespace

TEST_CASE("async-io acquire: invalid readable geometry fails before registering or acquiring") {
  fixture state;
  bool invalid = false;
  vtr::start_detached(invalid_geometry(state.source, invalid));
  CHECK(invalid);
  CHECK_EQ(state.pool.stats().acquire_failures, 0u);
  CHECK_EQ(state.pool.available(), 1u);
  CHECK_EQ(state.executor.run_ready(4), 0u);
}

TEST_CASE("async-io acquire: destroying a queued task removes its continuation") {
  fixture state;
  auto held = state.pool.try_acquire();
  bool done = false;
  vtr::lease storage;
  vtr::io::error error{};
  {
    auto waiting = acquire(state.source, {}, done, storage, error);
    waiting.handle().resume();
    held.reset();
    CHECK(state.executor.has_ready());
  }
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(8), 0u);
  CHECK_EQ(state.pool.available(), 1u);
}

TEST_CASE("async-io acquire: fixed source empty forever waits without recurring work") {
  fixture state;
  vtr::notifying_fixed_buffer_pool<64, 0, publication> pool(publication{&state.signal});
  vtr::io::waitable_buffer_source<decltype(pool), queue_policy> source(pool, state.signal);
  vtr::io::cancel_source cancel;
  bool done = false;
  vtr::lease storage;
  vtr::io::error error{};
  vtr::start_detached(acquire(source, cancel.token(), done, storage, error));
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(16), 0u);
  CHECK_EQ(pool.stats().acquire_failures, 1u);
  cancel.request_cancel();
  CHECK(!done);
  CHECK_EQ(state.executor.run_ready(16), 1u);
  CHECK(done);
  CHECK_EQ(error, vtr::io::error::canceled);
}
