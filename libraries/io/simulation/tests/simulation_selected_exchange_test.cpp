// Actual selected simulated exchange with fixed and refusing paged sources. Exhaustion
// has no recurring delivery timer; publication is observed on the injected owner queue.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/testing/exchange_source_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/sim/selected_exchange.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// Explicit owner-core queue for observing source publication independently of events.
struct queue_policy {
  struct node_type : queue_hook {
    std::coroutine_handle<> handle; // continuation owned by source registration
  };
  intrusive_queue<node_type> nodes; // queued publication observations
  void post(node_type& node) noexcept { nodes.push(node); }
  void unpost(node_type& node) noexcept { (void)nodes.remove(node); }
  void run() {
    // Drain one at a time from the actual queue, so a resumed endpoint may unpost
    // another endpoint safely during close.
    const auto bound = 64u;
    for (unsigned step = 0; step != bound; ++step) {
      auto* node = nodes.pop();
      if (node == nullptr)
        return;
      node->handle.resume();
    }
    panic("selected sim test: publication queue exceeded bound");
  }
};
using signal_type = io::buffer_release_signal<queue_policy>;
// Notify only after source storage/accounting is restored.
struct publication {
  signal_type* signal;
  void operator()() const noexcept { (*signal)(); }
};

template <class Pool>
void exhaustion(Pool& pool, queue_policy& queue, signal_type& signal) {
  io::waitable_buffer_source<Pool, queue_policy> source(pool, signal);
  sim::world world(19);
  sim::io_backend backend(world);
  const auto before = alloc::default_pool::stats();
  auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
  CHECK_EQ(alloc::default_pool::stats().allocations - before.allocations, 2u);
  std::printf("selected sim layouts: source=%zu handle=%zu endpoint=%zu\n", sizeof(source),
              sizeof(reader), sizeof(sim::detail::selected_exchange_end<decltype(source)>));
  CHECK_EQ(&reader.buffers().provider(), &pool);
  auto held = static_cast<buffer_pool&>(pool).try_acquire();
  auto read = reader.read();
  const std::byte bytes[]{std::byte{'o'}, std::byte{'k'}};
  auto write = writer.write(bytes);
  world.wait(world.now() + time::milliseconds(1));
  CHECK(!read.await_ready());
  CHECK(!write.await_ready());
  CHECK_EQ(world.pending_events(), 0u);
  const auto failures = pool.stats().acquire_failures;
  for (unsigned step = 0; step != 8; ++step) {
    world.wait(world.now() + time::milliseconds(1));
    queue.run();
  }
  CHECK_EQ(pool.stats().acquire_failures, failures);
  held.reset();
  CHECK(!read.await_ready());
  CHECK(!write.await_ready());
  queue.run();
  REQUIRE(write.await_ready());
  CHECK(write.await_resume());
  REQUIRE(read.await_ready());
  auto got = read.await_resume();
  REQUIRE(got);
  CHECK_EQ(got->size(), 2u);
  CHECK_EQ(got->bytes()[0], bytes[0]);
  got->reset();
  const auto before_close = alloc::default_pool::stats();
  reader.close();
  writer.close();
  CHECK_EQ(alloc::default_pool::stats().frees - before_close.frees, 2u);
  queue.run();
  world.wait(world.now() + time::milliseconds(1));
  CHECK_EQ(pool.available(), 1u);
  CHECK(queue.nodes.empty());
}
} // namespace

namespace {
template <class Stream>
task<void> read_and_close(Stream& reader, Stream& writer) {
  auto got = co_await reader.read();
  VTR_ASSERT(got);
  got->reset();
  reader.close();
  writer.close();
}
} // namespace

TEST_CASE("sim selected exchange: close from resumed read retains the active observer frame") {
  queue_policy queue;
  signal_type signal(queue);
  notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
  io::waitable_buffer_source source(pool, signal);
  sim::world world;
  sim::io_backend backend(world);
  auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
  auto held = pool.try_acquire();
  auto receive = read_and_close(reader, writer);
  receive.handle().resume();
  const std::byte bytes[]{std::byte{'x'}};
  auto write = writer.write(bytes);
  world.wait(world.now() + time::milliseconds(1));
  const auto before = alloc::default_pool::stats();
  held.reset();
  queue.run();
  // Only the inactive peer observer is freed. The running frame remains owned by
  // its backend endpoint through final suspend, independently of later cleanup.
  CHECK_EQ(alloc::default_pool::stats().frees - before.frees, 1u);
  CHECK(receive.done());
  world.wait(world.now() + time::milliseconds(1));
  REQUIRE(write.await_ready());
  bool closed = false;
  try {
    (void)write.await_resume();
  } catch (const state_conflict& error) {
    closed = error.is(errc::closed);
  }
  CHECK(closed);
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE("sim selected exchange: fixed source release recovers without timer retries") {
  queue_policy queue;
  signal_type signal(queue);
  notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
  exhaustion(pool, queue, signal);
}

TEST_CASE("sim selected exchange: refusing paged source release recovers without timer retries") {
  queue_policy queue;
  signal_type signal(queue);
  sim::faulty_allocator<> allocator(19);
  allocator.fail_after = 1;
  using allocator_type = alloc::allocator_ref<decltype(allocator)>;
  notifying_paged_buffer_pool<publication, allocator_type> pool(16384, publication{&signal},
                                                                allocator_type(allocator));
  exhaustion(pool, queue, signal);
}

namespace {
// Backend-owned simulated ends with the actual typed receive source at creation.
template <class Source>
struct selected_fixture {
  using stream_type = sim::selected_exchange_stream<Source>;
  sim::world* world;
  Source* source;
  sim::io_backend backend;
  selected_fixture(sim::world& owner, Source& buffers)
      : world(&owner), source(&buffers), backend(owner) {}
  task<std::pair<stream_type, stream_type>> connect() {
    co_return sim::make_selected_exchange_pair(backend, *source, *source);
  }
  bool exhausted(stream_type&, stream_type& writer) const noexcept {
    return writer.stats().no_buffer != 0;
  }
  std::size_t retained_source() const noexcept { return 0; }
  task<void> drain(exec::executor& executor) { co_await executor.sleep_for(time::milliseconds(1)); }
};
} // namespace

TEST_CASE("sim selected exchange: shared fixed and paged release cancel close drop lifecycle") {
  sim::world world(19);
  sim::virtual_clock clock(world);
  exec::executor executor{time::clock_ref(clock)};
  using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
  queue_type queue{&executor};
  io::buffer_release_signal<queue_type> signal(queue);
  using notify_type = io::testing::release_publication<decltype(signal)>;
  notifying_fixed_buffer_pool<64, 1, notify_type> fixed(notify_type{&signal});
  io::waitable_buffer_source fixed_source(fixed, signal);
  io::testing::report result;
  {
    selected_fixture fixture(world, fixed_source);
    exec::run(executor, io::testing::exchange_source_contract(fixture, fixed, executor, result),
              world);
  }
  if (!result.ok())
    std::fprintf(stderr, "%s: %s at %d\n", result.suite_case, result.expr, result.line);
  CHECK(result.ok());
  sim::faulty_allocator<> allocator(19);
  allocator.fail_after = 1;
  using allocator_type = alloc::allocator_ref<decltype(allocator)>;
  notifying_paged_buffer_pool<notify_type, allocator_type> paged(16384, notify_type{&signal},
                                                                 allocator_type(allocator));
  auto warm = paged.try_acquire();
  REQUIRE(warm);
  warm.reset();
  io::waitable_buffer_source paged_source(paged, signal);
  result = {};
  {
    selected_fixture fixture(world, paged_source);
    exec::run(executor, io::testing::exchange_source_contract(fixture, paged, executor, result),
              world);
  }
  if (!result.ok())
    std::fprintf(stderr, "%s: %s at %d\n", result.suite_case, result.expr, result.line);
  CHECK(result.ok());
}

TEST_CASE("sim selected exchange: canceled read retains admission until its terminal event") {
  CHECK(testing::panics([] {
    queue_policy queue;
    signal_type signal(queue);
    notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
    io::waitable_buffer_source source(pool, signal);
    sim::world world;
    sim::io_backend backend(world);
    auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
    io::cancel_source cancel;
    auto read = reader.read(cancel.token());
    cancel.request_cancel();
    auto second = reader.read();
    testing::exit_child(1); // no unrelated abandonment destructor can satisfy this
  }));
}

TEST_CASE("sim selected exchange: cancel then close reserves one canceled terminal") {
  queue_policy queue;
  signal_type signal(queue);
  notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
  io::waitable_buffer_source source(pool, signal);
  sim::world world;
  sim::io_backend backend(world);
  auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
  io::cancel_source cancel;
  auto read = reader.read(cancel.token());
  cancel.request_cancel();
  reader.close();
  CHECK(!read.await_ready());
  world.wait(world.now() + time::milliseconds(1));
  REQUIRE(read.await_ready());
  auto result = read.await_resume();
  REQUIRE(!result);
  CHECK_EQ(result.error(), io::error::canceled);
  writer.close();
  world.wait(world.now() + time::milliseconds(1));
  CHECK_EQ(pool.available(), 1u);
  CHECK(queue.nodes.empty());
}

TEST_CASE("sim selected exchange: explicit allocator recovery wakes a zero live paged source") {
  sim::world world(19);
  sim::virtual_clock clock(world);
  exec::executor executor{time::clock_ref(clock)};
  using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
  queue_type queue{&executor};
  io::buffer_release_signal<queue_type> signal(queue);
  using notify_type = io::testing::release_publication<decltype(signal)>;
  sim::faulty_allocator<> allocator(19);
  allocator.fail_after = 0;
  using allocator_type = alloc::allocator_ref<decltype(allocator)>;
  notifying_paged_buffer_pool<notify_type, allocator_type> pool(16384, notify_type{&signal},
                                                                allocator_type(allocator));
  io::waitable_buffer_source source(pool, signal);
  io::testing::report result;
  auto recover = [&allocator] { allocator.recover(); };
  {
    selected_fixture fixture(world, source);
    exec::run(executor,
              io::testing::exchange_source_external_recovery(fixture, pool, source, recover,
                                                             executor, result),
              world);
  }
  CHECK(result.ok());
  CHECK_EQ(pool.available(), 1u);
}
