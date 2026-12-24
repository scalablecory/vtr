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
  static constexpr as6500::config setup{.stops = 0b0001, .rstidx_pin = false}; // STOP1 alone

  explicit oscillator_gauge(std::int64_t now_ms) : heard_ms_(now_ms) {}

  // One turn of the program's loop. `waiting`: the converter's INTERRUPT pin is low.
  void poll(auto& tdc, bool waiting, std::int64_t now_ms) {
    if (waiting) {
      const auto read = tdc.drain([&](unsigned, tdc_raw edge) { take(edge, now_ms); });
      if (!read) // a pulse may be lost with it; the next one is as good
        say(now_ms, describe(read.error()));
    }
    if (now_ms - heard_ms_ < 3000)
      return;
    // No pulse for 3 s. A converter that is gone looks as if it had no edges: start it again.
    const auto started = tdc.start(setup);
    say(now_ms, !started      ? describe(started.error())
                : strays_ > 0 ? "edges, but none a second after another: noise, or a bad clock"
                              : "no pulse: check the antenna, the converter's clock and INTERRUPT");
    last_.reset(); // starting it cleared its count of periods
    heard_ms_ = now_ms;
    strays_ = 0;
  }

private:
  static void say(std::int64_t now_ms, const char* what) {
    std::printf("%5lld ms: %s\n", static_cast<long long>(now_ms), what);
  }
  void take(tdc_raw edge, std::int64_t now_ms) {
    if (last_) {
      const std::int64_t seconds = (now_ms - heard_ms_ + 500) / 1000; // more than 1 after a gap
      const std::int64_t late = seconds > 0 ? late_by(*last_, edge, seconds) / seconds : 0;
      if (seconds == 0 || late < -100'000'000 || late > 100'000'000) { // over 0.1 ms a second
        ++strays_;
        return;
      }
      std::printf("%5lld ms: %+.1f parts in a billion\n", static_cast<long long>(now_ms),
                  static_cast<double>(late) / 1000);
    }
    last_ = edge;
    heard_ms_ = now_ms;
    strays_ = 0;
  }

  std::optional<tdc_raw> last_; // the last pulse, and when it came
  std::int64_t heard_ms_;
  unsigned strays_ = 0; // edges since then that are no pulses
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
  if (const auto started = tdc.start(oscillator_gauge::setup); !started) {
    std::puts(describe(started.error()));
    return 1;
  }

  // An oscillator that runs 37.2 parts in a billion fast: a second has 37,200 ps too many.
  const auto edge_at = [&](std::uint64_t ps) {
    part.stop(0, static_cast<std::uint32_t>(ps / 100'000 % 0x100'0000),
              static_cast<std::uint32_t>(ps % 100'000));
  };
  // guide: world
  oscillator_gauge gauge(0);
  for (int ms = 1; ms <= 21'000; ++ms) { // 21 s, a millisecond a turn
    const int second = ms / 1000;
    const bool heard = second != 3 && (second < 5 || second > 9); // the antenna comes off twice
    if (ms % 1000 == 0 && heard && second < 14)
      edge_at(123'456'789 + static_cast<std::uint64_t>(second) * 1'000'000'037'200);
    if (ms == 11'300 || (second >= 14 && ms % 700 == 50)) // a spark, and later many
      edge_at(static_cast<std::uint64_t>(ms) * 1'000'000'000 + 123'456'789);
    part.absent = ms >= 17'500; // the converter's plug comes out
    gauge.poll(tdc, part.interrupt_low(), ms);
  }
  // guide: end
}
