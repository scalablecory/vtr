// A bakery adds up an order. One price is no number, and all that std::stod says is "stod".
#include "print_trace.hpp"

#include <cmath>
#include <initializer_list>
#include <string>

// noinline: or the compiler makes one function of these, and the trace shows only that one.
[[gnu::noinline]] int cents(const std::string& price) {
  return static_cast<int>(std::lround(std::stod(price) * 100));
}

[[gnu::noinline]] int add_up(std::initializer_list<const char*> prices) {
  int sum = 0;
  for (const char* price : prices)
    sum += cents(price);
  return sum;
}

int main() {
  try {
    std::printf("%d cents\n", add_up({"3.20", "2.80"}));
    std::printf("%d cents\n", add_up({"3.20", "free"}));
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
