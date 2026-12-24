// Learns what a tuning voltage does to an oscillator, then asks for a frequency.
#include <cstdio>
#include <vtr/servo/actuator.hpp>

namespace servo = vtr::servo;

// The oscillator on the bench. Its data sheet says that the DAC's 65536 codes pull it by 1 ppm
// to either side; this one pulls by 1.3, sits 0.2 high, and is not quite straight.
double measured_ppm(double code) {
  const double turn = (code - 32767.5) / 32767.5; // -1 to 1
  return 0.2 + 1.3 * turn + 0.1 * turn * turn;
}

int main() {
  // guide: learn
  servo::efc_model knob(0, 65535, 1e-6); // the data sheet's 1 ppm, to start with
  std::printf("before: for +0.5 ppm, code %.0f gives %+.4f ppm\n", knob.inverse(0.5e-6),
              measured_ppm(knob.inverse(0.5e-6)));

  for (const double code : {8000, 20000, 32000, 44000, 56000})
    knob.learn(code, measured_ppm(code) * 1e-6); // set it, wait, measure, tell

  std::printf("after:  for +0.5 ppm, code %.0f gives %+.4f ppm\n", knob.inverse(0.5e-6),
              measured_ppm(knob.inverse(0.5e-6)));
  // guide: end
}
