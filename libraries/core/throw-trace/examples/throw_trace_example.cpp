// A bakery adds up an order. One price is no number, and all that std::stod says is "stod".
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/throw_trace/print.hpp>

double add_up(const std::vector<std::string>& prices) {
  double sum = 0;
  for (const std::string& price : prices)
    sum += std::stod(price);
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
