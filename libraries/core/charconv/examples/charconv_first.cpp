// Adds up what somebody typed, and says what was wrong with the rest: charconv_first 12.50 7
#include <cstdio>
#include <span>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

int main(int argc, char** argv) {
  double sum = 0;
  int left_out = 0;
  for (const char* typed : std::span(argv, argc).subspan(1))
    if (const auto amount = cc::to_double(typed)) {
      sum += *amount;
    } else {
      std::printf("\"%s\": %s\n", typed, cc::describe(amount.error()));
      ++left_out;
    }
  std::printf("sum: %s\n", cc::fixed(sum, 2).c_str());
  return left_out == 0 ? 0 : 1;
}
