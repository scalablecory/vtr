// Who has a buffer, on each way that a transfer can end: the device is done, the driver returns,
// throws or is cancelled, the device is stopped, the driver itself ends. The pool says when a
// buffer is back, and the domain when its mapping is.
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/cached_memory.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/machine/transfers.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using machine::dma_direction;
using machine::dma_error;

namespace {
using ram = machine::testing::cached_memory<4096>;
using window = machine::linear_dma_domain<ram>;

// Buffers of 256 bytes, and which of them their owners have given back.
struct buffers {
  explicit buffers(std::span<std::byte> memory) : memory_(memory) {}
  lease take(std::size_t index) {
    return {memory_.data() + index * 256, 256,
            [](void* self, std::byte* storage) noexcept {
              static_cast<buffers*>(self)->back.push_back(storage);
            },
            this};
  }
  std::vector<std::byte*> back;

private:
  std::span<std::byte> memory_;
};

// What happens, in its order.
struct event_log {
  static inline std::string events;
  struct order {
    static void before_device() noexcept { events += "before "; }
    static void after_device() noexcept { events += "after "; }
  };
};
struct logging_domain : machine::testing::host_dma {
  auto map(const lease& buffer, dma_direction dir) noexcept {
    event_log::events += "map ";
    return host_dma::map(buffer, dir);
  }
  void unmap(const lease& buffer, dma_direction dir) noexcept {
    event_log::events += "unmap ";
    host_dma::unmap(buffer, dir);
  }
};

template <std::size_t N = 2>
struct bench {
  alignas(64) std::array<std::byte, 2048> memory{};
  buffers pool{memory};
  logging_domain domain;
  machine::transfers<logging_domain, event_log::order, N> transfers{domain};
};

// A coroutine that a test resumes, or destroys where it waits.
struct job {
  struct promise_type {
    job get_return_object() {
      return job{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::terminate(); }
  };
  explicit job(std::coroutine_handle<promise_type> at) : at_(at) {}
  job(const job&) = delete;
  ~job() { at_.destroy(); }
  void resume() { at_.resume(); }

private:
  std::coroutine_handle<promise_type> at_;
};

job read_one(auto& transfers, lease buffer, std::optional<lease>& result) {
  auto transfer = transfers.device_writes(buffer);
  if (!transfer)
    co_return;
  transfer->give([](dma_addr) {});
  co_await std::suspend_always{};
  result = transfer->received(16);
}
} // namespace

TEST_CASE("transfers: a device's data comes back in the caller's buffer, in order") {
  bench on;
  event_log::events.clear();
  lease buffer = on.pool.take(0);
  buffer.append(8);
  auto transfer = on.transfers.device_writes(buffer);
  REQUIRE(transfer.has_value());
  CHECK(buffer.empty()); // taken
  transfer->give([&](dma_addr to) {
    event_log::events += "start ";
    // Behind the bytes that it held, in a mapping that lets the device do that.
    CHECK(to == machine::testing::host_dma::address_of(on.memory.data() + 8));
    CHECK(on.domain.covers(on.memory.data() + 8, 248, dma_direction::from_device));
    on.memory[8] = std::byte{42};
  });
  const lease got = transfer->received(100);
  CHECK_EQ(got.size(), 108u);
  CHECK(got.bytes()[8] == std::byte{42});
  CHECK_EQ(event_log::events, "map before start after unmap ");
  CHECK_EQ(on.domain.live, 0);
  CHECK_EQ(on.domain.mismatched, 0);
  CHECK(on.pool.back.empty());
}

TEST_CASE("transfers: a device that reads gets the first byte, and the buffer comes back") {
  bench on;
  lease buffer = on.pool.take(1);
  buffer.append(100);
  buffer.trim_front(4);
  {
    auto transfer = on.transfers.device_reads(buffer);
    REQUIRE(transfer.has_value());
    transfer->give([&](dma_addr from) {
      CHECK(from == machine::testing::host_dma::address_of(on.memory.data() + 256 + 4));
      CHECK(on.domain.covers(on.memory.data() + 260, 96, dma_direction::to_device));
    });
    const lease same = transfer->finished();
    CHECK_EQ(same.size(), 96u);
    CHECK(on.pool.back.empty());
  }
  CHECK_EQ(on.pool.back.size(), 1u);
  CHECK_EQ(on.domain.live, 0);
  CHECK_EQ(on.domain.mismatched, 0);
}

TEST_CASE("transfers: a refused buffer stays with the caller") {
  bench<1> on;
  lease none;
  CHECK(on.transfers.device_writes(none).error() == dma_error::unaddressable);
  on.domain.capacity = 0;
  lease buffer = on.pool.take(0);
  CHECK(on.transfers.device_writes(buffer).error() == dma_error::exhausted);
  CHECK_EQ(buffer.capacity(), 256u);
  on.domain.capacity = -1;
  auto first = on.transfers.device_writes(buffer); // the refusal took no place
  REQUIRE(first.has_value());
  lease second = on.pool.take(1);
  CHECK(on.transfers.device_reads(second).error() == dma_error::exhausted);
  CHECK_EQ(second.capacity(), 256u);
  CHECK(on.pool.back.empty());
  CHECK_EQ(on.domain.live, 1);
}

TEST_CASE("transfers: a buffer that the device never heard of goes back at once") {
  bench on;
  lease buffer = on.pool.take(0);
  {
    auto transfer = on.transfers.device_writes(buffer);
  }
  CHECK_EQ(on.pool.back.size(), 1u);
  CHECK_EQ(on.domain.live, 0);
  CHECK_EQ(on.domain.mismatched, 0);
  CHECK_EQ(on.transfers.held_back(), 0u);
}

TEST_CASE("transfers: a doorbell that throws has given the buffer to the device") {
  bench on;
  lease buffer = on.pool.take(0);
  bool thrown = false;
  bool* const rung = new bool(false);
  try {
    auto transfer = on.transfers.device_writes(buffer);
    REQUIRE(transfer.has_value());
    transfer->give([&](dma_addr) {
      *rung = true; // the register is written, and then the driver's trace is full, say
      throw 7;
    });
  } catch (int) {
    thrown = *rung;
  }
  delete rung;
  CHECK(thrown);
  CHECK_EQ(on.transfers.held_back(), 1u);
  CHECK(on.pool.back.empty());
  CHECK_EQ(on.domain.live, 1); // the device can still reach it
  on.transfers.device_stopped();
  CHECK_EQ(on.transfers.held_back(), 0u);
  CHECK_EQ(on.pool.back.size(), 1u);
  CHECK_EQ(on.domain.live, 0);
}

TEST_CASE("transfers: a coroutine cancelled while it waits leaves its buffer with the device") {
  bench on;
  std::optional<lease> result;
  {
    job reading = read_one(on.transfers, on.pool.take(0), result);
    CHECK_EQ(on.transfers.held_back(), 0u); // somebody waits for it
  }
  CHECK(!result);
  CHECK_EQ(on.transfers.held_back(), 1u);
  CHECK(on.pool.back.empty());
  CHECK_EQ(on.domain.live, 1);
  on.transfers.device_stopped();
  CHECK_EQ(on.pool.back.size(), 1u);

  // One that is resumed has its data.
  job reading = read_one(on.transfers, on.pool.take(0), result);
  reading.resume();
  REQUIRE(result.has_value());
  CHECK_EQ(result->size(), 16u);
}

TEST_CASE("transfers: giving up more often than there are places is refused, not repeated") {
  bench<3> on;
  for (int round = 0; round < 3; ++round) { // the places come back each time
    on.pool.back.clear();
    for (std::size_t index = 0; index < 5; ++index) {
      lease buffer = on.pool.take(index);
      auto transfer = on.transfers.device_writes(buffer);
      CHECK_EQ(transfer.has_value(), index < 3);
      if (transfer)
        transfer->give([](dma_addr) {}); // and no word from the device
      else
        CHECK(transfer.error() == dma_error::exhausted);
    }
    CHECK_EQ(on.transfers.held_back(), 3u);
    // Only the two that were refused.
    CHECK(
        (on.pool.back == std::vector<std::byte*>{on.memory.data() + 768, on.memory.data() + 1024}));
    on.transfers.device_stopped();
    CHECK_EQ(on.pool.back.size(), 5u);
    CHECK_EQ(on.domain.live, 0);
  }
  CHECK_EQ(on.domain.mismatched, 0);
}

TEST_CASE("transfers: a device stopped while somebody waits gives an empty answer") {
  bench on;
  lease buffer = on.pool.take(0);
  auto waiting = on.transfers.device_writes(buffer);
  REQUIRE(waiting.has_value());
  waiting->give([](dma_addr) {});
  lease unheard = on.pool.take(1);
  auto not_given = on.transfers.device_writes(unheard);
  REQUIRE(not_given.has_value());

  on.transfers.device_stopped();
  CHECK_EQ(on.domain.live, 1); // the one that the device never had is as it was
  CHECK(on.pool.back.empty()); // and the other is its transfer's
  lease again = on.pool.take(2);
  CHECK(!on.transfers.device_writes(again)); // its place too
  CHECK(waiting->received(100).empty());
  CHECK_EQ(on.pool.back.size(), 1u);
  CHECK(on.transfers.device_writes(again).has_value());

  not_given->give([](dma_addr) {}); // the device runs again
  CHECK_EQ(not_given->received(10).size(), 10u);
  CHECK_EQ(on.domain.mismatched, 0);

  // One that is not asked any more ends as quietly.
  lease last = on.pool.take(3);
  {
    auto transfer = on.transfers.device_reads(last);
    REQUIRE(transfer.has_value());
    transfer->give([](dma_addr) {});
    on.transfers.device_stopped();
  }
  CHECK_EQ(on.transfers.held_back(), 0u);
  CHECK_EQ(on.domain.live, 0);
}

TEST_CASE("transfers: a device that claims more than the room has given nothing") {
  bench on;
  for (const std::size_t count : {std::size_t{256}, std::size_t{257}, ~std::size_t{0}}) {
    on.pool.back.clear();
    lease buffer = on.pool.take(0);
    auto transfer = on.transfers.device_writes(buffer);
    REQUIRE(transfer.has_value());
    transfer->give([](dma_addr) {});
    const lease got = transfer->received(count);
    CHECK_EQ(got.empty(), count > 256);
    CHECK_EQ(on.pool.back.size(), count > 256 ? 1u : 0u);
    CHECK_EQ(on.domain.live, 0);
  }
}

TEST_CASE("transfers: a transfer that moves is one transfer") {
  bench on;
  lease one = on.pool.take(0), two = on.pool.take(1);
  auto first = on.transfers.device_writes(one);
  auto second = on.transfers.device_writes(two);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  second->give([](dma_addr) {});
  *second = std::move(*first); // gives up what it was
  CHECK_EQ(on.transfers.held_back(), 1u);
  second->give([](dma_addr) {});
  auto third = std::move(*second);
  const lease got = third.received(1);
  CHECK(got.storage() == on.memory.data());
  CHECK_EQ(on.transfers.held_back(), 1u);
  on.transfers.device_stopped();
}

TEST_CASE("transfers: a driver that ends with buffers at the device loses them") {
  alignas(64) std::array<std::byte, 512> memory{};
  buffers pool(memory);
  machine::testing::host_dma domain;
  {
    machine::transfers<machine::testing::host_dma, ram::order, 2> transfers(domain);
    lease buffer = pool.take(0);
    auto transfer = transfers.device_writes(buffer);
    REQUIRE(transfer.has_value());
    transfer->give([](dma_addr) {});
  }
  CHECK(pool.back.empty()); // lost, and not used twice
  CHECK_EQ(domain.live, 1);
}

TEST_CASE("transfers: the words out of their order panic") {
  CHECK(testing::panics([] { // twice to the device
    bench on;
    lease buffer = on.pool.take(0);
    auto transfer = on.transfers.device_writes(buffer);
    transfer->give([](dma_addr) {});
    transfer->give([](dma_addr) {});
  }));
  CHECK(testing::panics([] { // done before it began
    bench on;
    lease buffer = on.pool.take(0);
    auto transfer = on.transfers.device_writes(buffer);
    transfer->finished();
  }));
  CHECK(testing::panics([] { // done twice
    bench on;
    lease buffer = on.pool.take(0);
    auto transfer = on.transfers.device_writes(buffer);
    transfer->give([](dma_addr) {});
    transfer->finished();
    transfer->finished();
  }));
}

TEST_CASE("transfers: a line that the buffer shares is refused for a device that writes") {
  ram::reset();
  window domain({ram::start, dma_addr{0x1000}, ram::bytes().size()});
  machine::transfers<window, ram::order, 1> transfers(domain);
  const auto writes = [&](std::size_t from, std::size_t size) {
    lease buffer = lease::borrow(ram::bytes().subspan(from, size));
    const auto transfer = transfers.device_writes(buffer);
    return transfer ? std::string_view("taken") : describe(transfer.error());
  };
  CHECK_EQ(writes(64, 128), "taken");
  CHECK_EQ(writes(65, 127), describe(dma_error::shares_a_line));
  CHECK_EQ(writes(64, 127), describe(dma_error::shares_a_line));
  lease buffer = lease::borrow(ram::bytes().subspan(65, 100));
  buffer.append(100);
  CHECK(transfers.device_reads(buffer).has_value());
}

TEST_CASE("cached memory: data arrives through map, the barriers and unmap, and not without") {
  ram::reset();
  window domain({ram::start, dma_addr{0x1000}, ram::bytes().size()});
  machine::transfers<window, ram::order, 1> transfers(domain);
  const auto at = [](dma_addr there) { return ram::start + (there - dma_addr{0x1000}); };
  const auto first = [](std::span<const std::byte> bytes) {
    return std::to_integer<int>(bytes.front());
  };

  lease buffer = lease::borrow(ram::bytes().subspan(128, 64));
  auto transfer = transfers.device_writes(buffer);
  REQUIRE(transfer.has_value());
  transfer->give([&](dma_addr to) { ram::seen_by_device(at(to), 1).front() = std::byte{5}; });
  CHECK_EQ(first(ram::bytes().subspan(128)), 0); // still what the cache has
  buffer = transfer->received(64);
  CHECK_EQ(first(buffer.bytes()), 5);
  buffer.bytes().front() = std::byte{6};
  CHECK_EQ(first(ram::seen_by_device(ram::start + 128, 1)), 5); // the other way around

  buffer.bytes().front() = std::byte{7};
  auto sending = transfers.device_reads(buffer);
  REQUIRE(sending.has_value());
  int sent = 0;
  sending->give([&](dma_addr from) { sent = first(ram::seen_by_device(at(from), 1)); });
  sending->finished();
  CHECK_EQ(sent, 7);
}

TEST_CASE("cached memory: a missing barrier is counted, and a reset forgets all") {
  ram::reset();
  window domain({ram::start, dma_addr{0x1000}, ram::bytes().size()});
  const lease buffer = lease::borrow(ram::bytes().first(64));
  const auto transfer = [&](bool before, bool after) {
    const std::size_t was = ram::out_of_order();
    (void)domain.map(buffer, dma_direction::from_device);
    if (before)
      ram::order::before_device();
    ram::seen_by_device(ram::start, 1).front() = std::byte{1};
    if (after)
      ram::order::after_device();
    domain.unmap(buffer, dma_direction::from_device);
    return ram::out_of_order() - was;
  };
  CHECK_EQ(transfer(true, true), 0u);
  CHECK_EQ(transfer(false, true), 1u);
  CHECK_EQ(transfer(true, false), 1u);
  CHECK_EQ(transfer(true, true), 0u);
  ram::reset();
  CHECK_EQ(ram::out_of_order(), 0u);
  CHECK(ram::bytes().front() == std::byte{0});

  // Written after the barrier: the next hand-over needs one of its own.
  ram::order::before_device();
  (void)domain.map(buffer, dma_direction::to_device);
  CHECK(ram::seen_by_device(ram::start, 1).front() == std::byte{0});
  CHECK_EQ(ram::out_of_order(), 1u);
  // Memory that the model does not have is no window's.
  std::byte elsewhere{};
  CHECK(!domain.map_static({&elsewhere, 1}));
}
