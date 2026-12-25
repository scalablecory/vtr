// A bakery adds up an order. One price is no number, and all that Microsoft's library says is
// "invalid stod argument". The trace says whose price it was.
// guide: bakery
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <string>
#include <vtr/throw_trace/print.hpp>

static double price_of(const std::string& text) { return std::stod(text); }

static double add_up(std::initializer_list<const char*> prices) {
  double sum = 0;
  for (const char* price : prices)
    sum += price_of(price);
  return sum;
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({"3.20", "2.80"}));
    std::printf("%.2f euros\n", add_up({"3.20", "free"}));
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e);
  }
}
// guide: end
