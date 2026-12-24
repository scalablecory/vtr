// Adds up what people typed into a form, and says what was wrong with the rest.
#include <cstdio>
#include <string_view>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

int main() {
  double sum = 0;
  for (const std::string_view typed : {"12.50", "7", ".25", "3,20", "12x", "", "1e999"}) {
    const auto amount = cc::to_double(typed);
    if (amount)
      sum += *amount;
    else
      std::printf("\"%.*s\": %s\n", static_cast<int>(typed.size()), typed.data(),
                  cc::describe(amount.error()));
  }
  char text[cc::max_fixed_chars(2)];
  const std::size_t length = cc::format_fixed(sum, 2, text);
  std::printf("sum: %.*s\n", static_cast<int>(length), text);
}
