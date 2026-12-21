// Isolated hosted allocation refusals at selected endpoint registration and resumed
// source delivery. Ordinary simulation consumers retain their allocation functions.
#include <cstdlib>
#include <new>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/selected_exchange.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
int refuse_after = -1;
}
[[gnu::noinline]] void* operator new(std::size_t size) {
  if (refuse_after >= 0 && refuse_after-- == 0) {
    refuse_after = -1;
    throw std::bad_alloc{};
  }
  auto* storage = std::malloc(size == 0 ? 1 : size);
  if (storage == nullptr)
    throw std::bad_alloc{};
  return storage;
}
[[gnu::noinline]] void operator delete(void* storage) noexcept { std::free(storage); }
void operator delete(void* storage, std::size_t) noexcept { ::operator delete(storage); }

using namespace vtr;
namespace {
// A queued publication observer, using the same source contract as real executors.
struct queue_policy {
  struct node_type : queue_hook {
    std::coroutine_handle<> handle; // source-owned continuation
  };
  intrusive_queue<node_type> nodes; // observation nodes owned by pending source waits
  void post(node_type& node) noexcept { nodes.push(node); }
  void unpost(node_type& node) noexcept { (void)nodes.remove(node); }
  void run() {
    for (unsigned step = 0; step != 64; ++step) {
      auto* node = nodes.pop();
      if (node == nullptr)
        return;
      node->handle.resume();
    }
    panic("selected allocation test: observation bound exceeded");
  }
};
using signal_type = io::buffer_release_signal<queue_policy>;
// Pool publication follows completed storage/accounting restoration.
struct publication {
  signal_type* signal;
  void operator()() const noexcept { (*signal)(); }
};
// Independent destruction oracle for a newly constructed, unregistered object.
struct counted {
  int* destroyed;
  explicit counted(int& counter) noexcept : destroyed(&counter) {}
  ~counted() { ++*destroyed; }
};
} // namespace

TEST_CASE("sim selected allocation: failed owner registration destroys the new object") {
  int destroyed = 0;
  sim::world world;
  sim::io_backend backend(world);
  bool threw = false;
  refuse_after = 1; // object succeeds, backend owner-vector growth fails
  try {
    (void)backend.make_selected<counted>(destroyed);
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  const bool consumed = std::exchange(refuse_after, -1) == -1;
  CHECK(threw);
  CHECK(consumed);
  CHECK_EQ(destroyed, 1);
  (void)backend.make_selected<counted>(destroyed);
  CHECK_EQ(destroyed, 1); // successful ownership remains with backend
}

TEST_CASE("sim selected allocation: resumed source delivery failure ends pending writes") {
  queue_policy queue;
  signal_type signal(queue);
  notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
  io::waitable_buffer_source<decltype(pool), queue_policy> source(pool, signal);
  sim::world world;
  sim::io_backend backend(world);
  auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
  const std::byte bytes[]{std::byte{'x'}};
  // Advance the real receive deque to its block boundary. Every preceding transfer
  // is an independent success control; the twelfth insertion needs its next node.
  for (unsigned index = 0; index != 11; ++index) {
    auto write = writer.write(bytes);
    world.wait(world.now() + time::milliseconds(1));
    REQUIRE(write.await_ready());
    CHECK(write.await_resume());
    auto read = reader.read();
    REQUIRE(read.await_ready());
    auto got = read.await_resume();
    REQUIRE(got);
    got->reset();
    queue.run();
    world.poll();
  }
  auto held = pool.try_acquire();
  auto read = reader.read();
  auto write = writer.write(bytes);
  auto follower = writer.write(bytes);
  world.wait(world.now() + time::milliseconds(1));
  REQUIRE(!write.await_ready());
  held.reset();
  refuse_after = 0; // real deque node allocation inside resumed source observation
  queue.run();
  const bool consumed = std::exchange(refuse_after, -1) == -1;
  CHECK(consumed);
  REQUIRE(write.await_ready());
  bool failed = false;
  try {
    (void)write.await_resume();
  } catch (const io_failure&) {
    failed = true;
  }
  CHECK(failed);
  REQUIRE(follower.await_ready());
  bool aborted = false;
  try {
    (void)follower.await_resume();
  } catch (const connection_failure& error) {
    aborted = error.is(errc::connection_aborted);
  }
  CHECK(aborted);
  REQUIRE(read.await_ready());
  bool reset = false;
  try {
    (void)read.await_resume();
  } catch (const connection_failure& error) {
    reset = error.is(errc::connection_reset);
  }
  CHECK(reset);
  const auto failures = pool.stats().acquire_failures;
  source.notify_recovery();
  queue.run();
  CHECK_EQ(pool.stats().acquire_failures, failures);
  writer.close();
  reader.close();
  world.wait(world.now() + time::milliseconds(1));
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE("sim selected allocation: first write event refusal leaves no issued operation") {
  queue_policy queue;
  signal_type signal(queue);
  notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
  io::waitable_buffer_source<decltype(pool), queue_policy> source(pool, signal);
  sim::world world;
  sim::io_backend backend(world);
  auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
  const std::byte bytes[]{std::byte{'x'}};
  bool threw = false;
  refuse_after = 0;
  try {
    auto unissued = writer.write(bytes);
    testing::exit_child(1); // an incorrectly accepted pending operation is not unwound
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  const bool consumed = std::exchange(refuse_after, -1) == -1;
  CHECK(threw);
  CHECK(consumed);
  auto read = reader.read();
  auto write = writer.write(bytes);
  world.wait(world.now() + time::milliseconds(1));
  REQUIRE(write.await_ready());
  CHECK(write.await_resume());
  REQUIRE(read.await_ready());
  auto got = read.await_resume();
  REQUIRE(got);
  got->reset();
  writer.close();
  reader.close();
  world.wait(world.now() + time::milliseconds(1));
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE("sim selected allocation: cancel terminal scheduler refusal takes explicit panic") {
  CHECK(testing::panics([] {
    // An unhandled bad_alloc through noexcept must not count as the explicit panic.
    std::set_terminate([] { testing::exit_child(1); });
    queue_policy queue;
    signal_type signal(queue);
    notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&signal});
    io::waitable_buffer_source<decltype(pool), queue_policy> source(pool, signal);
    sim::world world;
    sim::io_backend backend(world);
    auto [writer, reader] = sim::make_selected_exchange_pair(backend, source, source);
    io::cancel_source cancel;
    auto read = reader.read(cancel.token());
    refuse_after = 0; // first world event needs its owner-vector storage
    cancel.request_cancel();
    testing::exit_child(1); // no pending-operation destructor may satisfy the oracle
  }));
}
