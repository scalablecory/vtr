// The driver on the model of a part, through the simulated SPI controller, in one virtual
// time: what the driver's tests and the flash contract suite run on.
#pragma once

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/flash/testing/operations.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi_nor/device.hpp>
#include <vtr/spi_nor/testing/model.hpp>
#include <vtr/spi_nor/testing/sfdp_image.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::spi_nor::testing {

namespace ops = flash::testing;
using io::testing::caught;
using io::testing::thrown;

// A small part: 64 KiB, erased by 4, 32 and 64 KiB.
inline constexpr sfdp_facts small_facts{
    .bytes = 64 * 1024,
    .erases = {
        {{12, 0x20, {2, 1}, 0x21}, {15, 0x52, {9, 1}, 0x5c}, {16, 0xd8, {18, 1}, 0xdc}, {}}}};
// The same as the part it describes, written out so that the reader's mistakes show.
inline constexpr part small_part{
    .bytes = 64 * 1024,
    .page = 256,
    .address = addressing::three,
    .page_takes = {time::microseconds(200), time::microseconds(1200)},
    .erases = {{{4096, 0x20, 0x21, {time::milliseconds(48), time::milliseconds(384)}},
                {32768, 0x52, 0x5c, {time::milliseconds(160), time::milliseconds(1280)}},
                {65536, 0xd8, 0xdc, {time::milliseconds(304), time::milliseconds(2432)}},
                {}}}};

// A part and the driver's configuration for it.
struct setup {
  sfdp_facts facts = small_facts;
  model_config model{.chip = small_part};
  device_config driver{};
  bool no_table = false;
};

template <std::uint32_t BounceBytes = 320>
struct basic_fixture {
  using controller_type = spi::sim::controller<1>;
  using pool_type = fixed_buffer_pool<BounceBytes, 4>;
  using device_type = spi_nor::device<controller_type::device_type, pool_type>;

  explicit basic_fixture(const setup& s = {})
      : table(s.facts), media(s.model.chip.bytes),
        chip(time::clock_ref(clock), media, with_table(s.model, s.no_table)),
        line(*controller.attach({.max_hz = 50'000'000})), dev(ex, line, bounce, s.driver) {
    controller.connect(0, &chip);
  }
  basic_fixture(const basic_fixture&) = delete;
  basic_fixture& operator=(const basic_fixture&) = delete;
  // The one that has opened the part.
  static std::unique_ptr<basic_fixture> opened(const setup& s = {}) {
    auto f = std::make_unique<basic_fixture>(s);
    REQUIRE(f->open().completed);
    return f;
  }

  model_config with_table(model_config c, bool none) {
    if (!none)
      c.sfdp = table.bytes();
    return c;
  }

  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sfdp_image table;
  std::vector<std::byte> media;
  model chip;
  controller_type controller;
  controller_type::device_type line;
  pool_type bounce;
  fixed_buffer_pool<1024, 8> buffers;
  device_type dev;

  // --- what the contract suite asks of a fixture ---
  device_type& device() { return dev; }
  lease buffer() { return buffers.try_acquire(); }
  std::size_t buffers_free() { return buffers.available() + bounce.available(); }
  void cut_at(unsigned step) { chip.cut_at(step); }
  bool powered() { return chip.powered(); }
  void power_on() { chip.power_on(); }
  void stick() { chip.stick(); }
  void unstick() { chip.unstick(); }

  // The bus fails the transaction that comes after `others` more; before any is under way.
  void fail_transaction(unsigned others) {
    fail_armed = others != 0;
    fail_after = controller.transactions() + others - 1;
    if (others == 0)
      controller.fail_next(spi::error::fault);
  }
  bool fail_armed = false;
  std::uint64_t fail_after = 0;

  bool turn_once() {
    // While the transaction before it is on the bus.
    if (fail_armed && controller.transactions() == fail_after && controller.selected(0)) {
      controller.fail_next(spi::error::fault);
      fail_armed = false;
    }
    controller.advance_to(world.now());
    bool progress = controller.poll();
    progress |= ex.fire_timers() > 0;
    progress |= ex.run_ready(64) > 0;
    if (progress)
      return true;
    const time::instant next = std::min(ex.next_timer(), controller.next_due());
    if (next == time::instant::max())
      return false;
    world.wait(next);
    return true;
  }
  // Turns until `done` holds.
  bool turn_until(const std::function<bool()>& done) {
    for (int turns = 0; !done(); ++turns)
      if (turns > 5'000'000 || !turn_once())
        return false;
    return true;
  }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    return turn_until([&hook] { return hook.done; });
  }

  static task<void> open_task(basic_fixture& f, io::cancel_token token, ops::ending& out) {
    try {
      const auto done = co_await f.dev.open(token);
      out.completed = done.has_value();
      out.canceled = !done && done.error() == io::error::canceled;
    } catch (const vtr::failure& failed) {
      out.threw = {io::testing::kind_of(failed), failed.code()};
    }
  }
  ops::ending open(io::cancel_token token = {}) {
    ops::ending e;
    REQUIRE(run(open_task(*this, token, e)));
    return e;
  }
  ops::ending erase(std::uint64_t offset, std::uint64_t bytes, io::cancel_token token = {}) {
    ops::ending e;
    REQUIRE(run(ops::erase_into(*this, offset, bytes, token, e)));
    return e;
  }
  ops::ending program(std::uint64_t offset, std::uint32_t bytes, io::cancel_token token = {}) {
    ops::ending e;
    REQUIRE(run(ops::program_into(*this, offset, ops::filled(*this, bytes), token, e)));
    return e;
  }
  ops::ending read(std::uint64_t offset, std::uint32_t bytes) {
    ops::ending e;
    REQUIRE(run(ops::read_into(*this, offset, bytes, buffer(), {}, e)));
    return e;
  }
  // The part's cells of the range all hold `value`.
  bool cells(std::uint64_t offset, std::uint64_t bytes, std::byte value) {
    return std::ranges::all_of(std::span(media).subspan(offset, bytes),
                               [value](std::byte cell) { return cell == value; });
  }
  bool no_mistakes() { return chip.mistakes() == model_mistakes{}; }
};
using fixture = basic_fixture<>;

inline constexpr std::byte ones{0xff};
inline constexpr caught silent_part{thrown::io_failure, errc::not_connected};
inline constexpr caught stays_busy{thrown::io_failure, errc::timed_out};
inline constexpr caught part_failed{thrown::io_failure, errc::io_failure};
inline constexpr caught not_usable{thrown::invalid_argument, errc::unsupported};
inline constexpr caught write_protected{thrown::state_conflict, errc::read_only};
inline constexpr caught not_open{thrown::state_conflict, errc::closed};

} // namespace vtr::spi_nor::testing
