// A shop whose prices everybody may read and whose bills are for the customer that they are
// for: a filter reads the bearer token of each request below /me and finds the customer. The
// requests go to the router by a call. Exits 1 when an answer is wrong.
#include <print>
#include <string_view>
#include <vtr/web/testing/ask.hpp>

// guide: filter
#include <array>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;

struct customer {
  std::string_view name, bill;
};

struct shop {
  struct account {
    std::string_view token;
    customer owner;
  };
  std::array<account, 3> accounts{{{"q8Zr2vLw", {"Ann", "Ann: 12.50\n"}}, // from a database
                                   {"m3Xk9tPb", {"Bob", "Bob: 7.00\n"}},
                                   {"", {"Cat", "Cat: 3.00\n"}}}}; // has not signed in yet
};

// Who sends this request, or the answer 401: "Authorization: Bearer q8Zr2vLw" is Ann.
web::result<customer, web::unauthorized_t<"Bearer">> who_asks(shop& s,
                                                              web::field<"authorization"> given) {
  constexpr std::string_view scheme = "Bearer ";
  if (!vtr::http::iequal(given.value.substr(0, scheme.size()), scheme))
    return web::unauthorized<"Bearer">();
  const auto token = std::as_bytes(std::span(given.value.substr(scheme.size())));
  if (token.empty()) // else whoever sends none is the first account that has none
    return web::unauthorized<"Bearer">();
  for (const shop::account& each : s.accounts)
    if (vtr::crypto::equal(token, std::as_bytes(std::span(each.token)))) // not ==: see below
      return each.owner;
  return web::unauthorized<"Bearer">();
}

std::string_view prices() { return "lamp: 12.50\n"; }
std::string_view bill(const customer& c) { return c.bill; }
std::string_view news() { return "for customers only\n"; }

struct shop_api
    : web::routes<web::get<"/prices", prices>,
                  web::group<"/me", web::filter<who_asks>, // before each route of this group
                             web::get<"/bill", bill>, web::get<"/news", news>>> {};
// guide: end

int main() {
  shop s;
  web::router<shop_api, shop> app(s);
  struct {
    std::string_view target, authorization;
    int status;
  } const requests[] = {
      {"/prices", "", 200},
      {"/me/bill", "Bearer q8Zr2vLw", 200},
      {"/me/bill", "bearer m3Xk9tPb", 200},
      {"/me/news", "Bearer m3Xk9tPb", 200},
      {"/me/news", "", 401},
      {"/me/bill", "Bearer q8Zr2vL", 401},
      {"/me/bill", "Bearer ", 401},
      {"/me/bill", "Basic q8Zr2vLw", 401},
  };
  bool right = true;
  for (const auto& r : requests) {
    const auto got =
        web::testing::ask(app, "GET", r.target, {}, {.authorization = r.authorization});
    std::print("{} [{}]: {} {}", r.target, r.authorization, got.status, got.body);
    right = right && got.status == r.status;
  }
  return right ? 0 : 1;
}
