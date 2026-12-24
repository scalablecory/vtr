// The whole of a GPS-disciplined clock on a board: a timer catches the pulse, and a DAC with 65536
// steps pulls the quartz. Three quartzes: one as in its data sheet, one that pulls a third more,
// and one that is too fast for the DAC. Timer, DAC, quartz and receiver are simulated.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/servo/actuator.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;
namespace servo = vtr::servo;

namespace {
// The board, simulated: a quartz that the DAC pulls, the timer that it drives, and a receiver.
class board {
public:
  board(double own_rate, double pull)
      : quartz_(
            {.y0 = own_rate, .noise = {.q1 = 1e-24, .q2 = 1e-29}, .efc1 = pull, .code_max = 65535},
            7) {}
  std::uint64_t caught_at(std::int64_t second) {
    const auto pulse = gps_.pps(second);
    correction_ = pulse.qerr;
    return clocksim::capture_count(double(second) + pulse.error, quartz_.phase(), 240e6, 32);
  }
  double correction() const { return correction_; }
  void set_dac(std::int64_t code) { quartz_.step(1, 25, double(code)); }
  double truth() const { return quartz_.phase(); }

private:
  clocksim::oscillator quartz_;
  clocksim::gnss_receiver gps_{{}, 107};
  double correction_ = 0;
};

void run(const char* name, board hardware) {
  double sum = 0;
  // guide: dac
  gpsdo::discipline_config about;
  about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // the quartz, as in the first program
  about.measurement_variance = 2.4e-9 * 2.4e-9;         // the pulse, and the timer's 4 ns steps
  about.monitor.bias_allowance = 2.1e-9;                // half such a step, see below
  about.max_steer = 1e-7;                               // the DAC can do no more
  gpsdo::discipline loop(about);

  gpsdo::pps_phase<32> times({.capture_hz = 240'000'000});
  servo::efc_model knob(0, 65535, 1e-7);       // the data sheet: 0.1 ppm to each side of the middle
  servo::sigma_delta<2> between(0, 65535, 16); // for settings between two steps of the DAC
  double setting = 32768;

  for (std::int64_t second = 0; second < 3 * 3600; ++second) {
    const auto caught = hardware.caught_at(second);
    const auto now = loop.update(times.add(caught, second, hardware.correction()));

    const double before = knob.frequency(setting);
    setting = knob.inverse(before + now.request);   // stops at the end of the DAC's range,
    loop.applied(knob.frequency(setting) - before); // so this can be less than was asked for
    hardware.set_dac(between.next(std::llround(setting * 65536)));

    if (second >= 2 * 3600)
      sum += std::pow(hardware.truth() + loop.output_offset(), 2);
  }
  // guide: end
  std::printf("%-21s DAC at %5.0f, %s, off by %.0f ns\n", name, setting,
              loop.current_mode() == gpsdo::mode::lock ? "locked" : "not locked",
              std::sqrt(sum / 3600) * 1e9);
}
} // namespace

int main() {
  run("as in the data sheet:", board(3e-8, 1e-7));
  run("pulls a third more:", board(3e-8, 1.33e-7));
  run("too fast for the DAC:", board(1.5e-7, 1e-7));
}
