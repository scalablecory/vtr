// io::must: what a request gives, and each code that a plain await returns as a value, thrown.
#include <coroutine>
#include <cstddef>
#include <expected>
#include <memory>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/must.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using io::testing::caught;
using io::testing::failing_block_device;
using io::testing::failing_datagram_socket;
using io::testing::kind_of;
using io::testing::ready;
using io::testing::thrown;

namespace {

using bytes_done = io::completion<std::size_t>;

// What `work` threw.
task<void> note(task<void> work, caught& seen) {
  try {
    co_await std::move(work);
  } catch (const vtr::failure& failed) {
    seen = {kind_of(failed), failed.code()};
  }
}
caught run(task<void> work) {
  caught seen;
  (void)start_detached(note(std::move(work), seen));
  return seen;
}

task<void> read_one(io::error code, lease buffer) {
  failing_block_device disk{.err = code};
  (void)co_await io::must(disk.read_blocks(0, 1, std::move(buffer)));
}
task<void> flush_one(io::error code) {
  failing_block_device disk{.err = code};
  co_await io::must(disk.flush());
}
task<void> hear_one(io::error code) {
  failing_datagram_socket socket{.err = code};
  (void)co_await io::must(socket.receive_from(lease{}));
}

// A request like a device's: it cannot be moved, waits until it is resumed, and is awaited
// through what its operator co_await gives.
struct slow_read {
  std::coroutine_handle<>& waiter;
  struct awaiter {
    explicit awaiter(std::coroutine_handle<>& w) noexcept : waiter(w) {}
    awaiter(const awaiter&) = delete;
    awaiter& operator=(const awaiter&) = delete;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
    bytes_done await_resume() noexcept { return {std::size_t{7}, lease{}}; }
    std::coroutine_handle<>& waiter;
  };
  awaiter operator co_await() && noexcept { return awaiter(waiter); }
};

} // namespace

TEST_CASE("must gives the value and the buffer of a request that went well") {
  fixed_buffer_pool<64, 1> pool;
  std::size_t moved = 0, held = 0;
  const caught seen = run([](auto& from, std::size_t& n, std::size_t& live) -> task<void> {
    auto read = co_await io::must(ready<bytes_done>{{std::size_t{5}, from.try_acquire()}});
    n = read.value;
    live = read.buffer ? from.available() : 9;
  }(pool, moved, held));
  CHECK(seen == caught{});
  CHECK_EQ(moved, 5u);
  CHECK_EQ(held, 0u); // the buffer was still ours
  CHECK_EQ(pool.available(), 1u);
}

TEST_CASE("must gives what an outcome holds, also one that can only be moved") {
  int got = 0;
  const caught seen = run([](int& value) -> task<void> {
    const auto kept =
        co_await io::must(ready<io::outcome<std::unique_ptr<int>>>{std::make_unique<int>(3)});
    value = *kept;
    co_await io::must(ready<io::outcome<void>>{});
  }(got));
  CHECK(seen == caught{});
  CHECK_EQ(got, 3);
}

TEST_CASE("must throws the codes that a plain await returns, after the buffer went back") {
  fixed_buffer_pool<64, 1> pool;
  CHECK(run(read_one(io::error::canceled, pool.try_acquire())) ==
        caught{thrown::state_conflict, errc::canceled});
  CHECK_EQ(pool.available(), 1u);
  CHECK(run(read_one(io::error::no_buffer_space, pool.try_acquire())).kind == thrown::out_of_space);
  CHECK_EQ(pool.available(), 1u);
  CHECK(run(flush_one(io::error::canceled)) == caught{thrown::state_conflict, errc::canceled});
  // What ICMP says of a datagram is a value for a plain await too.
  CHECK(run(hear_one(io::error::connection_refused)).kind == thrown::connection_failure);
}

TEST_CASE("must lets through what the request itself throws") {
  CHECK(run(read_one(io::error::io_failure, lease{})).kind == thrown::io_failure);
}

TEST_CASE("must waits as the request does") {
  std::coroutine_handle<> waiter;
  std::size_t moved = 0;
  (void)start_detached([](std::coroutine_handle<>& w, std::size_t& n) -> task<void> {
    n = (co_await io::must(slow_read{w})).value;
  }(waiter, moved));
  REQUIRE(waiter != nullptr);
  CHECK_EQ(moved, 0u);
  waiter.resume();
  CHECK_EQ(moved, 7u);
}
