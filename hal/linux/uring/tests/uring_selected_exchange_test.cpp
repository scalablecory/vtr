// Selected native ring binding: queued source aliases, constructor exhaustion and
// publication teardown. No selected template is added to ordinary cost consumers.
#include <array>
#include <cstdio>
#include <linux/io_uring.h>
#include <optional>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/testing/exchange_source_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/selected_exchange.hpp>

using namespace vtr;

namespace {
// Owner-core intrusive test queue with explicit bounded observation.
struct queue_policy {
  struct node_type : queue_hook {
    std::coroutine_handle<> handle; // continuation owned by the pending source wait
  };
  intrusive_queue<node_type> nodes; // queued source observations
  void post(node_type& node) noexcept { nodes.push(node); }
  void unpost(node_type& node) noexcept { (void)nodes.remove(node); }
  void run() {
    auto ready = nodes.take();
    while (auto* node = ready.pop())
      node->handle.resume();
  }
};
using signal_type = io::buffer_release_signal<queue_policy>;
// All supported pool aliases publish after restoring their storage/accounting.
struct publication {
  signal_type* signal;
  void operator()() const noexcept { (*signal)(); }
};
using pool_type = notifying_fixed_buffer_pool<64, 1, publication>;
using source_type = io::waitable_buffer_source<pool_type, queue_policy>;
using binding_type = uring::selected_buffer_ring<source_type>;
using stream_type = uring::source_tcp_exchange_stream<source_type>;
static_assert(io::stream<stream_type>);
static_assert(io::abortable<stream_type>);
static_assert(io::blocking_event_source<binding_type>);

template <class Done>
void pump(uring::ring& ring, queue_policy& queue, Done done) {
  const auto deadline = uring::monotonic_clock{}.now() + time::seconds(5);
  while (!done()) {
    if (uring::monotonic_clock{}.now() > deadline)
      panic("selected exchange test: native completion exceeded bound");
    queue.run();
    ring.wait(uring::monotonic_clock{}.now() + time::milliseconds(1));
  }
}

task<void> accept_one(uring::tcp_listener& listener, uring::tcp_stream& stream) {
  auto accepted = co_await listener.accept();
  VTR_ASSERT(accepted);
  stream = std::move(*accepted);
}
task<void> connect_one(uring::ring& ring, io::ipv4_endpoint endpoint, uring::tcp_stream& stream) {
  auto connected = co_await uring::connect(ring, endpoint);
  VTR_ASSERT(connected);
  stream = std::move(*connected);
}
template <class Source>
task<void> native_transfer(uring::ring& ring, uring::selected_buffer_ring<Source>& binding,
                           bool& waiting, bool& done) {
  auto listener =
      uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  uring::tcp_stream a, b;
  co_await when_all(accept_one(listener, a), connect_one(ring, listener.local_endpoint(), b));
  uring::source_tcp_exchange_stream<Source> reader(std::move(a), binding);
  uring::source_tcp_exchange_stream<Source> writer(std::move(b), binding);
  VTR_ASSERT(&reader.buffers() == &binding.source());
  auto read = reader.read();
  const std::byte bytes[]{std::byte{'o'}, std::byte{'k'}};
  waiting = true;
  auto sent = co_await writer.write(bytes);
  VTR_ASSERT(sent);
  auto got = co_await read;
  VTR_ASSERT(got && got->size() == 2 && got->bytes()[0] == bytes[0]);
  got->reset();
  done = true;
}
template <class Source>
task<void> canceled_terminal(uring::ring& ring, uring::selected_buffer_ring<Source>& binding,
                             io::cancel_source& cancel, bool& issued, bool& done,
                             io::error expected = io::error::canceled,
                             uring::tcp_exchange_stream** exposed = nullptr) {
  auto listener =
      uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  uring::tcp_stream a, b;
  co_await when_all(accept_one(listener, a), connect_one(ring, listener.local_endpoint(), b));
  uring::source_tcp_exchange_stream<Source> reader(std::move(a), binding);
  uring::source_tcp_exchange_stream<Source> writer(std::move(b), binding);
  if (exposed != nullptr)
    *exposed = &reader;
  auto read = reader.read(cancel.token());
  const std::byte bytes[]{std::byte{'s'}};
  auto written = co_await writer.write(bytes);
  VTR_ASSERT(written);
  issued = true;
  try {
    auto got = co_await read;
    VTR_ASSERT(expected == io::error::canceled && !got && got.error() == expected);
  } catch (const state_conflict& failure) {
    VTR_ASSERT(expected == io::error::closed && failure.is(io::error::closed));
  }
  done = true;
}

task<void> capacity_loop(uring::ring& ring, binding_type& binding, exec::executor& executor,
                         bool inspect_wait) {
  io::cancel_source cancel;
  bool issued_a = false, issued_b = false, done_a = false, done_b = false;
  start_detached(canceled_terminal(ring, binding, cancel, issued_a, done_a));
  start_detached(canceled_terminal(ring, binding, cancel, issued_b, done_b));
  for (unsigned step = 0; !(issued_a && issued_b && binding.stats().waits == 2); ++step) {
    VTR_ASSERT(step < 128);
    co_await executor.sleep_for(time::milliseconds(1));
  }
  std::array<uring::ring::table_type::slot*, 32> occupied{};
  for (auto& slot : occupied) {
    slot = ring.table().allocate();
    VTR_ASSERT(slot != nullptr);
    slot->payload = {};
    auto* sqe = ring.sqe();
    VTR_ASSERT(sqe != nullptr);
    sqe->opcode = IORING_OP_NOP;
    sqe->user_data = ring.table().id_of(*slot).pack();
  }
  cancel.request_cancel();
  for (unsigned step = 0;; ++step) {
    VTR_ASSERT(step < 128 && !done_a && !done_b);
    bool completed = true;
    for (auto* slot : occupied)
      completed &= slot->state == io::slot_state::completed;
    if (completed)
      break;
    co_await executor.sleep_for(time::milliseconds(1));
  }
  for (auto* slot : occupied)
    ring.table().finish_slot(*slot);
  if (inspect_wait) {
    const auto before = ring.stats().sqes;
    binding.wait(time::instant::max()); // eligible terminal work must prevent idle blocking
    VTR_ASSERT(ring.stats().sqes == before + 2 && !done_a && !done_b);
  }
  for (unsigned step = 0; !(done_a && done_b && ring.table().in_use() == 0); ++step) {
    VTR_ASSERT(step < 128);
    co_await executor.sleep_for(time::milliseconds(1));
  }
}
} // namespace

TEST_CASE("uring selected exchange: executor and idle entry recover two capacity starved waiters") {
  for (bool inspect_wait : {false, true}) {
    CHECK(testing::holds_in_child([inspect_wait] {
      alarm(5);
      uring::sized_ring<32> ring;
      VTR_ASSERT(ring.init());
      uring::monotonic_clock clock;
      exec::executor executor{time::clock_ref(clock)};
      queue_policy queue;
      signal_type signal(queue);
      pool_type pool(publication{&signal});
      source_type source(pool, signal);
      auto held = pool.try_acquire();
      {
        binding_type binding(ring, source, {.entries = 4, .spare = 0});
        exec::run(executor, capacity_loop(ring, binding, executor, inspect_wait), binding);
        VTR_ASSERT(binding.stats().ready == 0 && !held.empty());
      }
      alarm(0);
      return queue.nodes.empty();
    }));
  }
}

TEST_CASE("uring selected ring: alias release recovers constructor exhaustion on observation") {
  uring::sized_ring<> ring;
  REQUIRE(ring.init());
  queue_policy queue;
  signal_type signal(queue);
  pool_type pool(publication{&signal});
  source_type source(pool, signal);
  buffer_pool& alias = pool;
  auto held = alias.try_acquire();
  const auto before = alloc::default_pool::stats();
  {
    binding_type binding(ring, source, {.entries = 4, .spare = 1});
    CHECK_EQ(alloc::default_pool::stats().allocations - before.allocations, 1u);
    CHECK_EQ(&binding.source().provider(), &pool);
    CHECK_EQ(binding.stats().ready, 0u);
    const auto failures = pool.stats().acquire_failures;
    queue.run();
    CHECK_EQ(pool.stats().acquire_failures, failures);
    held.reset();
    CHECK_EQ(binding.stats().ready, 0u);
    queue.run();
    CHECK_EQ(binding.stats().ready, 1u);
    CHECK_EQ(binding.stats().acquired, 1u);
  }
  CHECK_EQ(alloc::default_pool::stats().frees - before.frees, 1u);
  CHECK(queue.nodes.empty());
  CHECK_EQ(pool.available(), 1u);
  std::printf("selected layouts: ring=%zu binding=%zu native_stream=%zu selected_stream=%zu\n",
              sizeof(uring::buffer_ring), sizeof(binding_type), sizeof(uring::tcp_exchange_stream),
              sizeof(stream_type));
}

TEST_CASE("uring selected ring: destroying a queued observer unposts before source teardown") {
  uring::sized_ring<> ring;
  REQUIRE(ring.init());
  queue_policy queue;
  signal_type signal(queue);
  pool_type pool(publication{&signal});
  source_type source(pool, signal);
  {
    binding_type binding(ring, source, {.entries = 4, .spare = 0});
    auto held = pool.try_acquire();
    held.reset();
    REQUIRE(!queue.nodes.empty());
  }
  REQUIRE(queue.nodes.empty());
  queue.run();
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE("uring selected ring: capacity preserves custom native waiters until publication") {
  alarm(5); // bounds a broken capacity snapshot that repeatedly relinks this waiter
  uring::sized_ring<> ring;
  REQUIRE(ring.init());
  queue_policy queue;
  signal_type signal(queue);
  pool_type pool(publication{&signal});
  source_type source(pool, signal);
  binding_type binding(ring, source, {.entries = 4, .spare = 0});
  struct custom_waiter : uring::buffer_waiter {
    unsigned calls = 0; // only the registered source-release callback changes this
  } waiter;
  waiter.retry = [](uring::buffer_waiter* node) noexcept {
    ++static_cast<custom_waiter*>(node)->calls;
  };
  binding.native().wait_for_release(waiter);
  const auto submitted = ring.stats().sqes;
  for (unsigned step = 0; step != 8; ++step)
    CHECK(!binding.poll());
  CHECK(waiter.linked());
  CHECK_EQ(waiter.calls, 0u);
  CHECK_EQ(ring.stats().sqes, submitted);
  auto held = pool.try_acquire();
  held.reset();
  queue.run();
  CHECK_EQ(waiter.calls, 1u);
  CHECK(!waiter.linked());
  alarm(0);
}

TEST_CASE("uring selected exchange: unrelated native events never retry an empty source") {
  uring::sized_ring<> ring;
  REQUIRE(ring.init());
  queue_policy queue;
  signal_type signal(queue);
  pool_type pool(publication{&signal});
  source_type source(pool, signal);
  auto held = pool.try_acquire();
  {
    binding_type binding(ring, source, {.entries = 4, .spare = 0});
    bool waiting = false, done = false;
    start_detached(native_transfer(ring, binding, waiting, done));
    pump(ring, queue, [&] { return waiting && binding.stats().waits != 0; });
    const auto failures = pool.stats().acquire_failures;
    const auto submissions = ring.stats().sqes;
    for (unsigned step = 0; step != 8; ++step) {
      auto* slot = ring.table().allocate();
      REQUIRE(slot != nullptr);
      slot->payload = {};
      auto* sqe = ring.sqe();
      REQUIRE(sqe != nullptr);
      sqe->opcode = IORING_OP_NOP;
      sqe->user_data = ring.table().id_of(*slot).pack();
      ring.table().abandon(*slot);
      pump(ring, queue, [&] {
        (void)binding.poll();
        return ring.table().in_use() == 0;
      });
    }
    CHECK(!done);
    CHECK_EQ(pool.stats().acquire_failures, failures);
    CHECK_EQ(ring.stats().sqes, submissions + 8);
    held.reset();
    pump(ring, queue, [&] { return done && ring.table().in_use() == 0; });
  }
  CHECK_EQ(pool.available(), 1u);
}

template <class Pool>
void alias_recovery(Pool& pool, queue_policy& queue, signal_type& signal) {
  uring::sized_ring<> ring;
  REQUIRE(ring.init());
  io::waitable_buffer_source<Pool, queue_policy> source(pool, signal);
  auto held = static_cast<buffer_pool&>(pool).try_acquire();
  {
    uring::selected_buffer_ring binding(ring, source, {.entries = 4, .spare = 0});
    bool waiting = false, done = false;
    start_detached(native_transfer(ring, binding, waiting, done));
    pump(ring, queue, [&] { return waiting && binding.stats().waits != 0; });
    const auto failures = pool.stats().acquire_failures;
    for (unsigned step = 0; step != 8; ++step) {
      queue.run();
      ring.wait(uring::monotonic_clock{}.now() + time::milliseconds(1));
    }
    CHECK_EQ(pool.stats().acquire_failures, failures);
    held.reset();
    CHECK(!done);
    pump(ring, queue, [&] { return done && ring.table().in_use() == 0; });
    CHECK_EQ(binding.stats().taken, 1u);
    CHECK_EQ(binding.stats().returned, 1u);
  }
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE("uring selected exchange: actual TCP read recovers an exhausted fixed source alias") {
  queue_policy queue;
  signal_type signal(queue);
  pool_type pool(publication{&signal});
  alias_recovery(pool, queue, signal);
}

TEST_CASE("uring selected exchange: actual TCP read recovers a refusing paged source alias") {
  queue_policy queue;
  signal_type signal(queue);
  sim::faulty_allocator<> allocator(19);
  allocator.fail_after = 1;
  using allocator_type = alloc::allocator_ref<decltype(allocator)>;
  notifying_paged_buffer_pool<publication, allocator_type> pool(16384, publication{&signal},
                                                                allocator_type(allocator));
  alias_recovery(pool, queue, signal);
}

namespace {
// Actual TCP endpoints and registration bound to the shared test's selected source.
template <class Source>
struct selected_fixture {
  using stream_type = uring::source_tcp_exchange_stream<Source>;
  uring::sized_ring<> ring;
  std::optional<uring::selected_buffer_ring<Source>> binding;
  explicit selected_fixture(Source& source) {
    VTR_ASSERT(ring.init());
    binding.emplace(ring, source, uring::buffer_ring_config{.entries = 4, .spare = 0});
  }
  task<std::pair<stream_type, stream_type>> connect() {
    auto listener =
        uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
    uring::tcp_stream a, b;
    co_await when_all(accept_one(listener, a), connect_one(ring, listener.local_endpoint(), b));
    co_return std::pair{stream_type(std::move(a), *binding), stream_type(std::move(b), *binding)};
  }
  bool exhausted(stream_type& reader, stream_type&) const noexcept {
    return reader.stats().buffer_waits != 0;
  }
  std::size_t retained_source() const noexcept { return binding->stats().ready; }
  task<void> drain(exec::executor& executor) {
    for (unsigned step = 0; step != 128; ++step) {
      if (ring.table().in_use() == 0)
        co_return;
      co_await executor.sleep_for(time::milliseconds(1));
    }
    panic("selected exchange test: native ownership failed to drain");
  }
};
} // namespace

TEST_CASE("uring selected exchange: shared fixed and paged release cancel close drop lifecycle") {
  uring::monotonic_clock clock;
  exec::executor executor{time::clock_ref(clock)};
  using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
  queue_type queue{&executor};
  io::buffer_release_signal<queue_type> signal(queue);
  using notify_type = io::testing::release_publication<decltype(signal)>;
  notifying_fixed_buffer_pool<64, 1, notify_type> fixed(notify_type{&signal});
  io::waitable_buffer_source fixed_source(fixed, signal);
  io::testing::report result;
  {
    selected_fixture fixture(fixed_source);
    exec::run(executor, io::testing::exchange_source_contract(fixture, fixed, executor, result),
              *fixture.binding);
  }
  CHECK_EQ(fixed.available(), 1u);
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
    selected_fixture fixture(paged_source);
    exec::run(executor, io::testing::exchange_source_contract(fixture, paged, executor, result),
              *fixture.binding);
  }
  CHECK_EQ(paged.available(), 1u);
  if (!result.ok())
    std::fprintf(stderr, "%s: %s at %d\n", result.suite_case, result.expr, result.line);
  CHECK(result.ok());
}

TEST_CASE("uring selected exchange: explicit allocator recovery wakes a zero live paged source") {
  uring::monotonic_clock clock;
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
    selected_fixture fixture(source);
    exec::run(executor,
              io::testing::exchange_source_external_recovery(fixture, pool, source, recover,
                                                             executor, result),
              *fixture.binding);
  }
  CHECK(result.ok());
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE(
    "uring selected exchange: native slot and SQE recovery progresses active and terminal waits") {
  for (unsigned mode = 0; mode != 12; ++mode) {
    CHECK(testing::holds_in_child([mode] {
      // A broken recovery drain must fail within the child rather than hang a suite.
      alarm(5);
      const bool sqe_starved = (mode & 1) != 0;
      const bool close = (mode & 2) != 0;
      const bool late_release = mode >= 10;
      const bool release = mode < 4 || (mode >= 8 && !late_release);
      const bool active = mode >= 8;
      uring::sized_ring<32> ring;
      VTR_ASSERT(ring.init(sqe_starved ? 8 : 256));
      queue_policy queue;
      signal_type signal(queue);
      pool_type pool(publication{&signal});
      source_type source(pool, signal);
      auto held = pool.try_acquire();
      {
        binding_type binding(ring, source, {.entries = 4, .spare = 0});
        io::cancel_source cancel;
        bool issued = false, done = false;
        uring::tcp_exchange_stream* reader = nullptr;
        if (active)
          start_detached(native_transfer(ring, binding, issued, done));
        else
          start_detached(canceled_terminal(ring, binding, cancel, issued, done,
                                           close ? io::error::closed : io::error::canceled,
                                           &reader));
        pump(ring, queue, [&] { return issued && binding.stats().waits != 0; });
        std::array<uring::ring::table_type::slot*, 32> storage{};
        const std::span occupied(storage.data(), sqe_starved ? 8u : 32u);
        if (sqe_starved)
          ring.set_enter_hook([](void*, unsigned, unsigned) noexcept { return -EAGAIN; }, nullptr);
        // Genuine NOP submissions occupy the native table until CQE observation.
        for (auto& slot : occupied) {
          slot = ring.table().allocate();
          VTR_ASSERT(slot != nullptr);
          slot->payload = {};
          auto* sqe = ring.sqe();
          VTR_ASSERT(sqe != nullptr);
          sqe->opcode = IORING_OP_NOP;
          sqe->user_data = ring.table().id_of(*slot).pack();
        }
        if (!active) {
          if (close)
            reader->close();
          else
            cancel.request_cancel();
        }
        if (release)
          held.reset();
        queue.run(); // callback re-registers: no native slot is free, but this returns
        if (done || binding.stats().ready != (release ? 1u : 0u))
          testing::exit_child(1);
        const auto failures = pool.stats().acquire_failures;
        const auto sqes = ring.stats().sqes;
        const auto exhausted = ring.table().stats().exhausted;
        const auto attempted = ring.table().stats().submitted;
        for (unsigned step = 0; step != 8; ++step)
          (void)binding.poll();
        if (done || pool.stats().acquire_failures != failures || ring.stats().sqes != sqes ||
            ring.table().stats().exhausted != exhausted ||
            ring.table().stats().submitted != attempted)
          testing::exit_child(1);
        ring.set_enter_hook(nullptr, nullptr);
        pump(ring, queue, [&] {
          for (auto* slot : occupied)
            if (slot->state != io::slot_state::completed)
              return false;
          return true;
        });
        for (auto* slot : occupied)
          ring.table().finish_slot(*slot);
        const auto publications = binding.stats().published;
        (void)binding.poll(); // observe returned slots without another source publication
        if (done || binding.stats().published != publications)
          testing::exit_child(1);
        if (late_release) {
          const auto before = ring.stats().sqes;
          const auto acquire_failures = pool.stats().acquire_failures;
          (void)binding.poll();
          if (ring.stats().sqes != before || pool.stats().acquire_failures != acquire_failures)
            testing::exit_child(1);
          held.reset();
          queue.run();
        }
        pump(ring, queue, [&] { return done && ring.table().in_use() == 0; });
      }
      held.reset();
      alarm(0);
      return pool.available() == 1;
    }));
  }
}

TEST_CASE("uring selected exchange: reader recycling and original source release are distinct") {
  uring::sized_ring<> ring;
  REQUIRE(ring.init());
  queue_policy queue;
  signal_type signal(queue);
  pool_type pool(publication{&signal});
  source_type source(pool, signal);
  const auto epoch = signal.epoch();
  {
    binding_type binding(ring, source, {.entries = 4, .spare = 1});
    bool waiting = false, done = false;
    start_detached(native_transfer(ring, binding, waiting, done));
    pump(ring, queue, [&] { return done && ring.table().in_use() == 0; });
    CHECK_EQ(binding.stats().recycled, 1u);
    CHECK_EQ(binding.stats().returned, 0u);
    CHECK_EQ(binding.stats().ready, 1u);
    CHECK_EQ(pool.available(), 0u);
    CHECK_EQ(signal.epoch(), epoch); // original provider did not receive this release
  }
  CHECK_EQ(signal.epoch(), epoch + 1); // unregister returns its retained original lease
  CHECK_EQ(pool.available(), 1u);
  CHECK(queue.nodes.empty());
}
