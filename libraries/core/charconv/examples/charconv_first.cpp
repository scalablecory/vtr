// Adds up what people typed into a form, and says what was wrong with the rest.
#include <cstdio>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

int main() {
  double sum = 0;
  for (const char* typed : {"12.50", "7", ".25", "3,20", "12x", "", "1e999"})
    if (const auto amount = cc::to_double(typed))
      sum += *amount;
    else
      std::printf("\"%s\": %s\n", typed, cc::describe(amount.error()));
  std::printf("sum: %s\n", cc::fixed(sum, 2).c_str());
}
