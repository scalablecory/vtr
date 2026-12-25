// Holds an LED between two of its 256 brightness steps.
#include <cstdio>
#include <vtr/servo/between_steps.hpp>

int main() {
  // guide: between
  vtr::servo::between_steps led(0, 255); // the PWM's steps

  double sum = 0;
  for (int frame = 1; frame <= 1000; ++frame) {
    const auto step = led.next(3.1); // step 3 is too dark, step 4 far too bright
    sum += double(step);
    if (frame <= 24)
      std::printf("%d ", int(step));
  }
  std::printf("...\non average %.3f\n", sum / 1000);
  // guide: end
}
