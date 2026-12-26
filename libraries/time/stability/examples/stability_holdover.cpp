// Says how far a clock drifts when its reference is lost, from a record made while it had
// one: how far it was ahead, in nanoseconds, a line each second, "-" where one is missing.
#include <cstdio>
#include <cstdlib>
#include <vtr/stability/left_alone.hpp>

using namespace vtr;

int main() {
  // guide: alone
  // Loses the reference at every second of the record. Each time the clock keeps the rate it
  // showed over the last hour, and is looked at 1 minute, 10 minutes, 1 hour and 4 hours on.
  static stability::left_alone<14'400, 3600> clock(
      {.sample_every = timebase::s(1),
       .after = {timebase::s(60), timebase::s(600), timebase::s(3600), timebase::s(14'400)}});
  for (char line[64]; std::scanf("%63s", line) == 1;) {
    char* end;
    const double ns = std::strtod(line, &end);
    if (end == line)
      clock.skip();
    else
      clock.add(timebase::ahead(timebase::ns(ns)));
  }
  std::puts("alone for   typically off by   at worst   tried");
  for (const auto& after : clock.table())
    std::printf("%4.0f min    %8.2f us     %8.2f us   %d times\n", after.span.seconds() / 60,
                after.typical.us(), after.worst.us(), int(after.tried));
  // guide: end
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the table"), 1;
}
