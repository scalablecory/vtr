// Shows the lamps of a shop, or sells some.
#include "lamp_shop.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

// The whole word as a number of at least 1, or 0.
int number(const char* word) {
  int value = 0;
  const char* const end = word + std::strlen(word);
  const auto [last, wrong] = std::from_chars(word, end, value);
  return wrong == std::errc{} && last == end && value > 0 ? value : 0;
}

// What was asked for: a lamp of number 0 is none.
struct order {
  int lamp = 0, pieces = 0;
  const char* customer = "";
};

task<bool> serve(auto& net, postgres::database_config where, order wanted) {
  postgres::database shop(net, where);
  if (wanted.lamp == 0)
    co_return co_await show_lamps(shop);
  co_return co_await sell(shop, wanted.lamp, wanted.pieces, wanted.customer);
}

int main(int argc, char** argv) try {
  const char* const password = std::getenv("LAMP_SHOP_PASSWORD"); // others can see argv
  order wanted;
  if (argc == 6 && std::string_view(argv[2]) == "sell")
    wanted = {number(argv[3]), number(argv[4]), argv[5]};
  if (password == nullptr || (argc != 2 && (wanted.lamp == 0 || wanted.pieces == 0)))
    return std::puts("usage: LAMP_SHOP_PASSWORD=... lamp_shop USER@HOST/DATABASE "
                     "[sell LAMP PIECES CUSTOMER]"),
           1;
  const bool good = net::run(
      [&](auto& net) { return serve(net, {.address = argv[1], .password = password}, wanted); });
  return end_of_output(good ? 0 : 1);
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
