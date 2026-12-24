// How wrong is this oscillator? It clocks an AS6500, a GPS receiver's pulse per second goes
// to STOP1, and the program says how many periods too many or too few a second had.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/sciosense/testing/as6500_model.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace as6500 = vtr::sciosense::as6500;
using vtr::gpsdo::tdc_raw;

// guide: late
// How much later than `seconds` after `from` the edge `to` came, in picoseconds by the
// oscillator. It is right as long as they are less than 0.8 s off, however long ago `from` was.
std::int64_t late_by(tdc_raw from, tdc_raw to, std::int64_t seconds) {
  auto periods = (std::int64_t{to.refid} - from.refid - seconds * 10'000'000) & 0xff'ffff;
  if (periods >= 0x80'0000)
    periods -= 0x100'0000;
  return periods * 100'000 + to.stop - from.stop;
}
// guide: end

// guide: gauge
class oscillator_gauge {
public:
  // One turn of the program's loop. `waiting`: the converter's INTERRUPT pin is low.
  void poll(auto& tdc, bool waiting, std::int64_t now_ms) {
    if (waiting) {
      const auto read = tdc.drain([&](unsigned, tdc_raw pulse) { take(pulse, now_ms); });
      if (!read) // a pulse may be lost with it; the next one is as good
        std::printf("%5lld ms: %s\n", static_cast<long long>(now_ms), describe(read.error()));
    }
    if (now_ms - heard_ms_ < 3000)
      return;
    // Nothing for 3 s. A converter that is gone looks as if it had no edges, so ask it.
    heard_ms_ = now_ms;
    last_.reset(); // starting it clears its count
    const auto started = tdc.start({.stops = 0b0001});
    std::printf("%5lld ms: %s\n", static_cast<long long>(now_ms),
                started ? "no pulse: is the antenna connected?" : describe(started.error()));
  }

private:
  void take(tdc_raw pulse, std::int64_t now_ms) {
    const std::int64_t seconds = (now_ms - heard_ms_ + 500) / 1000; // more than 1 after a gap
    if (last_ && seconds > 0) {
      const std::int64_t late = late_by(*last_, pulse, seconds);
      if (late > -100'000'000 && late < 100'000'000) // 0.1 ms: beyond it, a stray edge
        std::printf("%5lld ms: %+.1f parts in a billion\n", static_cast<long long>(now_ms),
                    static_cast<double>(late) / 1000 / static_cast<double>(seconds));
    }
    last_ = pulse;
    heard_ms_ = now_ms;
  }

  std::optional<tdc_raw> last_;
  std::int64_t heard_ms_ = 0;
};
// guide: end

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::spi_controller<1> controller;
  vtr::sciosense::testing::as6500_model part(clock);
  controller.attach(0, part);
  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, clock);
  if (const auto started = tdc.start({.stops = 0b0001}); !started) {
    std::puts(describe(started.error()));
    return 1;
  }

  // An oscillator that runs 37.2 parts in a billion fast: a second has 37,200 ps too many.
  const auto edge_at = [&](std::uint64_t ps) {
    part.stop(0, static_cast<std::uint32_t>(ps / 100'000 % 0x100'0000),
              static_cast<std::uint32_t>(ps % 100'000));
  };
  // guide: world
  oscillator_gauge gauge;
  for (int ms = 1; ms <= 17'000; ++ms) { // 17 s, a millisecond a turn
    const int second = ms / 1000;
    const bool heard = second != 3 && (second < 5 || second > 9); // the antenna comes off twice
    if (ms % 1000 == 0 && heard)
      edge_at(123'456'789 + static_cast<std::uint64_t>(second) * 1'000'000'037'200);
    if (ms == 11'300) // a spark
      edge_at(11'300'123'456'789);
    part.absent = ms >= 13'500; // the converter's plug comes out
    gauge.poll(tdc, part.interrupt_low(), ms);
  }
  // guide: end
}
