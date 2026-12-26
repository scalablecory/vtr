// Adds up what somebody typed, and says what was wrong with the rest: charconv_first 12.50 7
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/charconv/floating.hpp>
#include <vtr/core/output.hpp>

namespace cc = vtr::charconv;

int main(int argc, char** argv) {
  if (argc < 2)
    return std::fputs("usage: charconv_first NUMBER...\n", stderr), 1;
  double sum = 0;
  bool good = true;
  for (const char* typed : std::span(argv, argc).subspan(1))
    if (const auto amount = cc::to_double(typed)) {
      sum += *amount;
    } else {
      std::fprintf(stderr, "\"%s\": %s\n", typed, cc::describe(amount.error()));
      good = false;
    }
  if (!std::isfinite(sum)) // each was a number, and all of them together are too much
    return std::fputs("the sum is out of range\n", stderr), 1;
  std::printf("sum: %s\n", cc::fixed(sum, 2).c_str());
  return vtr::end_of_output(good ? 0 : 1);
}
