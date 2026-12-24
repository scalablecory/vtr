// The card driver's tests' fixture: a simulated card and host (testing/sim_card.hpp) under
// `Card` (sd::card, or sd::high_speed_card), on the virtual clock. It checks on
// destruction that the driver broke no card rule.
#pragma once

#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace vtr::sd::tests {

inline constexpr std::uint32_t buf_size = 32768;
inline constexpr std::uint32_t buf_count = 8;
struct aligned_pool {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
};

// The card throws its failures (decision 0096): the helpers below return a thrown
// failure's code as the status, with an empty buffer, and record its kind here
// (thrown::none: nothing thrown).
using io::testing::thrown;
inline thrown last_thrown = thrown::none;
template <class Op>
task<void> settle(Op op, io::completion<std::size_t>& out) {
  last_thrown = thrown::none;
  try {
    out = co_await std::move(op);
  } catch (const vtr::failure& e) {
    out = {std::unexpected(e.code()), {}};
    last_thrown = io::testing::kind_of(e);
  }
}

template <class Card, class Host = testing::sim_host>
struct card_fixture {
  explicit card_fixture(testing::card_options o = {}, bool start = true)
      : sc(o), host(sc), card(host, ex) {
    if (start)
      up = init().has_value();
  }
  ~card_fixture() {
    for (const char* v : sc.violations)
      std::fprintf(stderr, "  the driver broke a card rule: %s\n", v);
    CHECK(sc.violations.empty() || expect_violations);
  }
  card_fixture(const card_fixture&) = delete;
  card_fixture& operator=(const card_fixture&) = delete;

  testing::sim_card sc;
  Host host;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  Card card;
  aligned_pool buffers;
  bool up = false;
  bool expect_violations = false;
  std::function<void()> each_pass; // called by run() after each look at the host

  using device_type = Card;
  Card& device() { return card; }
  lease buffer() { return buffers.pool.try_acquire(); }
  std::size_t buffers_free() { return buffers.pool.available(); }
  void lose_unflushed() {}                     // nothing is volatile: what completed is on the card
  void fail_device() { host.present = false; } // every request: not_connected

  bool run(task<void> t, time::duration limit = time::seconds(60)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = world.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 2'000'000)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= host.poll();
      if (each_pass)
        each_pass();
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max() || d > end)
        return false;
      world.wait(d);
    }
    return true;
  }

  static task<void> init_into(Card& c, io::result<void>& out) { out = co_await c.init({}); }
  io::result<void> init() {
    io::result<void> out = std::unexpected(io::error::closed);
    REQUIRE(run(init_into(card, out)));
    return out;
  }
  static task<void> read_into(Card& c, std::uint64_t lba, std::uint32_t n, lease buf,
                              io::cancel_token t, io::completion<std::size_t>& out) {
    co_await settle(c.read_blocks(lba, n, std::move(buf), t), out);
  }
  io::completion<std::size_t> read(std::uint64_t lba, std::uint32_t n = 1) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(read_into(card, lba, n, buffer(), {}, out)));
    return out;
  }
  static task<void> write_into(Card& c, std::uint64_t lba, lease data,
                               io::completion<std::size_t>& out) {
    co_await settle(c.write_blocks(lba, std::move(data)), out);
  }
  io::completion<std::size_t> write(std::uint64_t lba, std::uint32_t n, std::uint8_t v) {
    lease data = buffer();
    std::memset(data.append(n * 512).data(), v, n * 512);
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(write_into(card, lba, std::move(data), out)));
    return out;
  }
  void fill(std::uint64_t lba, std::uint8_t v) { std::memset(sc.block(lba).data(), v, 512); }
  std::size_t count(std::uint8_t cmd) const {
    return static_cast<std::size_t>(std::count(sc.log.begin(), sc.log.end(), cmd));
  }
};

template <class Fixture>
void contract_case(const char* name, testing::card_options o = {}) {
  Fixture f(o);
  REQUIRE(f.up);
  const auto r = io::testing::run_block_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

} // namespace vtr::sd::tests
