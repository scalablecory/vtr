// What the byte-stream presentation takes from `new` and gives back, counted.
// The main async_io_test executable retains the process's ordinary allocation functions.
#include "queue_stream.hpp"

#include <cstdlib>
#include <new>
#include <optional>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/testing/testing.hpp>

namespace {
bool tracking = false;
void* tracked_state = nullptr;
std::size_t allocations = 0;
std::size_t frees = 0;
} // namespace

[[gnu::noinline]] void* operator new(std::size_t bytes) {
  void* pointer = std::malloc(bytes == 0 ? 1 : bytes);
  if (pointer == nullptr)
    throw std::bad_alloc{};
  if (tracking) {
    ++allocations;
    tracked_state = pointer;
  }
  return pointer;
}

[[gnu::noinline]] void operator delete(void* pointer) noexcept {
  if (pointer != nullptr && pointer == tracked_state) {
    ++frees;
    tracked_state = nullptr;
  }
  std::free(pointer);
}
void operator delete(void* pointer, std::size_t) noexcept { ::operator delete(pointer); }

using namespace vtr::io;
using vtr::io::test::queue_state;
using vtr::io::test::queue_stream;
using adapted = stream_as_byte_stream<queue_stream>;

TEST_CASE(
    "async-io adapter allocation: one state and two shutdown frames release at last reference") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  // Warm only the allocator's own setup before counting the two shutdown frames.
  void* warm = vtr::alloc::default_pool::allocate(64);
  REQUIRE(warm != nullptr);
  vtr::alloc::default_pool::deallocate(warm, 64);
  const auto before = vtr::alloc::default_pool::stats();
  allocations = 0;
  frees = 0;
  std::optional<adapted> stream;
  tracking = true;
  stream.emplace(queue_stream(state));
  tracking = false;
  CHECK_EQ(allocations, 1u);
  CHECK_EQ(frees, 0u);
  {
    auto read = stream->read(pool.try_acquire());
    stream->shutdown_write();
    const auto issued = vtr::alloc::default_pool::stats();
    CHECK_EQ(issued.allocations - before.allocations, 2u);
    stream.reset();
    state.poll();
    const auto terminal = vtr::alloc::default_pool::stats();
    CHECK_EQ(terminal.frees - before.frees, 2u);
    CHECK_EQ(frees, 0u);
    bool closed = false;
    try {
      (void)read.await_resume();
    } catch (const vtr::state_conflict& failure) {
      closed = failure.code() == error::closed;
    }
    CHECK(closed);
    CHECK_EQ(frees, 0u);
  }
  CHECK_EQ(frees, 1u);
  CHECK(tracked_state == nullptr);
  CHECK_EQ(pool.available(), 8u);
}
