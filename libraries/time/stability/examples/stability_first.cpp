// Says how steady a clock is, from how far it was ahead, in nanoseconds, a line each second,
// with "-" where a second is missing.
#include <cstdio>
#include <cstdlib>
#include <vtr/robust/outliers.hpp>
#include <vtr/stability/steadiness.hpp>

using namespace vtr;

int main() {
  static stability::steadiness<10'000> clock({.sample_every = timebase::s(1)});
  static robust::outliers<31> odd({.sigmas = 20, .step = 1});
  for (char line[64]; std::scanf("%63s", line) == 1;) {
    char* end;
    const double ns = std::strtod(line, &end);
    if (end == line || odd.add(ns))
      clock.skip(); // missing, or it cannot be
    else
      clock.add(timebase::ahead(timebase::ns(ns)));
  }

  std::printf("%d of %d seconds missing\n", int(clock.skipped()), int(clock.count()));
  std::puts("over        rate changes by   19 times in 20 from, to");
  for (const auto& over : clock.table()) // 1, 10, 100, ... seconds, as far as it has them
    std::printf("%5.0f s     %.2e          %.2e  %.2e\n", over.span.seconds(), over.deviation,
                over.low, over.high);
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the table"), 1;
}
