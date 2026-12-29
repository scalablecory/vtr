// A shop's prices for everybody, and each customer's bill for that customer alone:
//   GET /prices    GET /me/bill, with "Authorization: Bearer <the customer's token>"
#include <array>
#include <print>
#include <span>
#include <string_view>
#include <vtr/crypto/bytes.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct customer {
  std::string_view name, bill;
};
struct account {
  std::string_view token;
  customer owner;
};
struct shop {
  std::array<account, 2> accounts{{{"q8Zr2vLw", {"Ann", "Ann: 12.50\n"}}, // from a database
                                   {"m3Xk9tPb", {"Bob", "Bob: 7.00\n"}}}};
};

// The filter: which customer asks, or the answer 401.
web::result<customer, web::unauthorized_t<"Bearer">> who_asks(const shop& s,
                                                              web::field<"authorization"> given) {
  constexpr std::string_view scheme = "Bearer ";
  if (!given.value.starts_with(scheme))
    return web::unauthorized<"Bearer">();
  const auto token = std::as_bytes(std::span(given.value.substr(scheme.size())));
  for (const account& each : s.accounts)
    if (crypto::equal(token, std::as_bytes(std::span(each.token)))) // its time tells no guesser
      return each.owner;
  return web::unauthorized<"Bearer">();
}

std::string_view prices() { return "lamp: 12.50\n"; }
std::string_view bill(const customer& asking) { return asking.bill; }

struct shop_api : web::routes<web::get<"/prices", prices>,
                              web::group<"/me", web::filter<who_asks>, // before all in this group
                                         web::get<"/bill", bill>>> {};

int main() try {
  const shop corner;
  net::run([&](auto& net) { return web::serve<shop_api>(net, corner); });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
