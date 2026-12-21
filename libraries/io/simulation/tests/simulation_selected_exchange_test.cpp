// Actual selected simulated exchange with fixed and refusing paged sources. Exhaustion
// has no recurring delivery timer; publication is observed on the injected owner queue.
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/sim/selected_exchange.hpp>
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
  auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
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
  reader.close();
  writer.close();
  queue.run();
  world.wait(world.now() + time::milliseconds(1));
  CHECK_EQ(pool.available(), 1u);
  CHECK(queue.nodes.empty());
}
} // namespace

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
