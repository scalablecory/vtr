// What sdio's bus tests share: a simulated card and controller, a bus over them on a virtual
// clock, and one call per operation that runs it to its end and gives what it returned or
// threw. On destruction it checks that neither the bus nor the test broke a rule of the
// card, and that every buffer came back.
#pragma once

#include <cstdio>
#include <cstring>
#include <optional>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::sdio::testing {

using io::testing::thrown;

// How an operation ended: a value, or a kind and a code.
struct ending {
  thrown kind = thrown::none;
  io::error code{};
  bool canceled = false;
  bool finished = false;
  bool operator==(const ending&) const = default;
};
inline constexpr ending good{.finished = true};
inline constexpr ending was_canceled{.canceled = true, .finished = true};
inline constexpr ending threw(thrown kind, io::error code) {
  return {.kind = kind, .code = code, .finished = true};
}
inline constexpr ending gone = threw(thrown::io_failure, io::error::not_connected);
inline constexpr ending failed = threw(thrown::io_failure, io::error::io_failure);
inline constexpr ending late = threw(thrown::io_failure, io::error::timed_out);
inline constexpr ending over = threw(thrown::state_conflict, io::error::closed);
inline constexpr ending refused = threw(thrown::invalid_argument, io::error::invalid_argument);

// How a plain call ended.
template <class Call>
ending calling(Call call) {
  try {
    (void)call();
  } catch (const failure& e) {
    return threw(io::testing::kind_of(e), e.code());
  }
  return good;
}

// The tests' buffers, one set for all: a test that keeps one fails at its fixture's end.
inline constexpr std::uint32_t buffer_size = 0x4'0000, buffer_count = 4;
struct pool_type {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buffer_size, buffer_count)];
  buffer_pool pool{memory, buffer_size, buffer_count};
};
inline pool_type buffers;

struct fixture {
  using bus_type = sdio::bus<sim_io_host>;
  using function_type = bus_type::function_type;

  explicit fixture(card_options o = {}, bool start = true) : card(o), host(card), ex_bus(ex, host) {
    if (start) {
      REQUIRE(run(bus().start()) == good);
      card.log.clear();
      host.commands.clear();
    }
  }
  ~fixture() {
    for (const char* v : card.violations)
      std::fprintf(stderr, "  a card rule was broken: %s\n", v);
    for (const char* v : host.violations)
      std::fprintf(stderr, "  a host rule was broken: %s\n", v);
    CHECK((card.violations.empty() && host.violations.empty()) || expect_violations);
    CHECK_EQ(buffers.pool.available(), buffer_count);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  sim_io_card card;
  sim_io_host host;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  bus_type ex_bus;
  bool expect_violations = false;

  bus_type& bus() { return ex_bus; }
  lease buffer() { return buffers.pool.try_acquire(); }

  // An operation in progress: its ending and what it returned.
  template <class T>
  struct started {
    ending end;
    std::optional<T> value;
  };
  template <class T>
  static task<void> settle(task<io::outcome<T>> op, started<T>& out) {
    try {
      auto r = co_await std::move(op);
      out.end.canceled = !r;
      if constexpr (!std::is_void_v<T>) {
        if (r)
          out.value = *r;
      }
    } catch (const failure& e) {
      out.end = {.kind = io::testing::kind_of(e), .code = e.code()};
    }
    out.end.finished = true;
  }
  static task<void> settle(task<io::outcome<void>> op, ending& out) {
    try {
      out.canceled = !co_await std::move(op);
    } catch (const failure& e) {
      out = {.kind = io::testing::kind_of(e), .code = e.code()};
    }
    out.finished = true;
  }
  struct moved {
    ending end;
    std::size_t bytes = 0;
    lease buffer;
  };
  static task<void> settle(task<io::completion<std::size_t>> op, moved& out) {
    try {
      auto r = co_await std::move(op);
      out.end.canceled = !r.status;
      out.bytes = r.status ? *r.status : 0;
      out.buffer = std::move(r.buffer);
    } catch (const failure& e) {
      out.end = {.kind = io::testing::kind_of(e), .code = e.code()};
    }
    out.end.finished = true;
  }

  // Runs what can run until `done` or, with nothing left before it, the clock is at `limit`
  // from now. False: not done.
  template <class Done>
  bool until(Done done, time::duration limit = time::seconds(100)) {
    const time::instant end = world.now() + limit;
    for (int spins = 0; !done(); ++spins) {
      REQUIRE(spins < 2'000'000);
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      if (done())
        return true;
      progress |= host.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max() || next > end) {
        world.wait(end);
        return false;
      }
      world.wait(next);
    }
    return true;
  }
  void go(time::duration how_long = {}) {
    (void)until([] { return false; }, how_long);
  }

  ending run(task<io::outcome<void>> op) {
    ending e;
    start_detached(settle(std::move(op), e));
    REQUIRE(until([&] { return e.finished; }));
    return e;
  }
  started<std::uint8_t> run(task<io::outcome<std::uint8_t>> op) {
    started<std::uint8_t> s;
    start_detached(settle(std::move(op), s));
    REQUIRE(until([&] { return s.end.finished; }));
    return s;
  }
  moved run(task<io::completion<std::size_t>> op) {
    moved m;
    start_detached(settle(std::move(op), m));
    REQUIRE(until([&] { return m.end.finished; }));
    return m;
  }

  // Function `n`, enabled.
  function_type enabled(std::uint8_t n, std::uint32_t block = 0) {
    auto f = bus().function(n);
    REQUIRE(run(f.enable({.block_size = block})) == good);
    card.log.clear();
    host.commands.clear();
    return f;
  }
  // A buffer with `n` bytes that count up from `first`.
  lease pattern(std::uint32_t n, std::uint8_t first = 1) {
    lease data = buffer();
    for (std::byte& b : data.append(n))
      b = std::byte{first++};
    return data;
  }
};

} // namespace vtr::sdio::testing
