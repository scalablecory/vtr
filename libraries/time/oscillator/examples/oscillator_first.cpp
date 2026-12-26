// Learns how a clock's rate follows the temperature. Reads a line for each comparison with a
// better clock: seconds since the start, how far ahead the clock was (s), and the temperature.
#include <cstdio>
#include <vtr/oscillator/crystal.hpp>

using namespace vtr;

int main() {
  oscillator::crystal clock(
      {.kind = oscillator::watch_crystal, .compared_to = timebase::ms(1)}); // how well you compare

  double now = -1, off, celsius;
  while (std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3)
    clock.compare(
        {.at = timebase::s(now), .offset = timebase::ahead(timebase::s(off)), .celsius = celsius});
  if (!std::feof(stdin) || now < 0)
    return std::fputs("each line has to have three numbers\n", stderr), 1;

  const auto day = timebase::s(86'400);
  std::puts("at       gains in a day");
  for (const int degrees : {0, 5, 10, 15, 20, 25}) {
    const auto then = clock.predict(timebase::s(now), degrees);
    std::printf("%2d C     %+.3f s, give or take %.3f%s\n", degrees,
                then.rate.gained_in(day).ahead().seconds(), then.within.of(day).seconds(),
                then.seen ? "" : "  (it was never like that)");
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the table"), 1;
}
