// Holds an LED between two of its 256 brightness steps.
#include <cstdio>
#include <vtr/servo/actuator.hpp>

namespace servo = vtr::servo;

int main() {
  // guide: between
  servo::sigma_delta<1> led(0, 255, 8);  // steps 0 to 255, asked for in 256ths of a step
  const int wanted = 3 * 256 + 256 / 10; // 3.1: step 3 is too dark, step 4 far too bright

  double sum = 0;
  for (int frame = 1; frame <= 1000; ++frame) {
    const auto step = led.next(wanted); // what to write to the PWM in this frame
    sum += double(step);
    if (frame <= 24)
      std::printf("%d ", int(step));
  }
  std::printf("...\non average %.3f\n", sum / 1000);
  // guide: end
}
