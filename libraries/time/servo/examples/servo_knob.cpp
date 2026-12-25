// Learns what a tuning voltage does to an oscillator, then asks for a rate.
#include <cstdio>
#include <vtr/servo/knob.hpp>

using namespace vtr;
using timebase::fast, timebase::per_million;

namespace {
// The oscillator on the bench. Its data sheet says that the DAC's 65536 codes pull it by 1 ppm
// to either side; this one pulls by 1.3, sits 0.2 high, and is not quite straight.
timebase::rate measured(double code) {
  const double turn = (code - 32767.5) / 32767.5; // -1 to 1
  return fast(per_million(0.2 + 1.3 * turn + 0.1 * turn * turn));
}

void ask(const char* when, const servo::knob& knob, timebase::rate wanted) {
  const auto code = knob.code_for(wanted);
  std::printf("%-18s code %5d gives %+.4f ppm\n", when, int(code),
              measured(double(code)).fast().per_million());
}
} // namespace

int main() {
  // guide: learn
  servo::knob knob({.lowest = 0, .highest = 65535, .pull = per_million(1)}); // the data sheet's
  const auto wanted = fast(per_million(0.5));
  ask("by the data sheet:", knob, wanted);

  knob.learn(32'000, measured(32'000)); // set it, wait, measure, tell
  ask("one measurement:", knob, wanted);

  for (const int code : {8000, 20'000, 44'000, 56'000})
    knob.learn(code, measured(code));
  ask("five:", knob, wanted);

  if (!knob.reaches(fast(per_million(2))))
    std::puts("it cannot be made 2 ppm fast");
  // guide: end
}
