// A TMP117 on an I2C bus with one time for all: the program's timers and the part's own clock.
#pragma once

#include <cstdint>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>
#include <vtr/time/time.hpp>

namespace ti_bench {

using namespace vtr;

// The part's clock as a clock of the executor, and as what runs while every task waits.
struct one_time {
  serial_bus::sim::clock us;
  [[nodiscard]] time::instant now() noexcept {
    return {static_cast<std::int64_t>(us.now_us()) * 1000};
  }
};

struct thermometer_bench {
  one_time clock;
  exec::executor time{time::clock_ref(clock)};
  serial_bus::sim::i2c_controller<1> wire;
  ti::testing::tmp117_model part{clock.us};
  fixed_buffer_pool<16, 1> buffers;
  i2c::immediate<serial_bus::sim::i2c_controller<1>> bus{wire, 400'000};
  using chip_type = i2c::attached_chip<i2c::immediate<serial_bus::sim::i2c_controller<1>>::device,
                                       fixed_buffer_pool<16, 1>>;
  ti::tmp117::thermometer<chip_type, exec::executor> sensor{chip(), time};

  // One look, with the time that it takes.
  serial_bus::result<ti::tmp117::temperature> look(ti::tmp117::config wanted) {
    return exec::run(time, sensor.latest(wanted), *this);
  }
  void pass(std::uint32_t milliseconds) noexcept { clock.us.advance(1000 * milliseconds); }

  // The part loses its power for a moment before the transaction of this number, from 0 on.
  std::uint64_t power_fails_before = ~std::uint64_t{0};

  // io::blocking_event_source.
  bool poll() noexcept {
    if (wire.transactions() == power_fails_before) {
      part.power_on();
      power_fails_before = ~std::uint64_t{0};
    }
    return bus.poll();
  }
  void wait(time::instant until) noexcept {
    REQUIRE(until != time::instant::max()); // nothing would come
    if (until > clock.now())
      clock.us.advance(static_cast<std::uint64_t>((until - clock.now()).ns + 999) / 1000);
  }

private:
  chip_type chip() {
    REQUIRE(wire.attach(0x48, part));
    auto attached = i2c::chip_at(bus, buffers, 0x48, 400'000);
    REQUIRE(attached.has_value());
    return *std::move(attached);
  }
};

} // namespace ti_bench
