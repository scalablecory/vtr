// Keeps a leaking tank at 50 litres with a valve that can only let water in.
#include <algorithm>
#include <cstdio>
#include <vtr/servo/controller.hpp>

using vtr::timebase::s;

int main() {
  double litres = 38;

  std::puts("second   litres   the valve is open by");
  // guide: valve
  vtr::servo::controller valve({.time_constant = s(30),
                                .effect = 0.2, // open by 1, it lets in 0.2 litres a second
                                .least = 0,
                                .most = 1});
  for (int second = 0; second <= 300; ++second) {
    const double open = valve.update({.wanted = 50, .is = litres}, s(1));
    if (second % 60 == 0)
      std::printf("%4d     %6.2f   %.2f\n", second, litres, open);
    litres += 0.2 * open - 0.05; // it leaks; the loop finds out by itself
  }
  // guide: end
}
