// Asks the house's API without a network: each request goes to the router by a call.
#include "house.hpp"
#include <print>
#include <string_view>
#include <vtr/web/router.hpp>
#include <vtr/web/testing/ask.hpp>

using web::testing::ask;

// guide: checks
int main() {
  house home;
  web::router<house_api, house> app(home);
  int wrong = 0;
  const auto expect = [&](const web::testing::answer& got, int status, std::string_view body) {
    if (got.status == status && got.body == body)
      return;
    ++wrong;
    std::println("wanted {} {}\n   got {} {}", status, body, got.status, got.body);
  };
  expect(ask(app, "GET", "/rooms"), 200, "[]");
  expect(ask(app, "POST", "/rooms", R"({"name":"attic","wanted":16})"), 201,
         R"({"id":0,"name":"attic","wanted":16})");
  for (int i = 1; i < 8; ++i)
    (void)ask(app, "POST", "/rooms", R"({"name":"cell","wanted":12})");
  expect(ask(app, "POST", "/rooms", R"({"name":"one too many","wanted":12})"), 507,
         "Insufficient Storage\n");
  expect(ask(app, "PUT", "/rooms/3", R"({"name":"cell","wanted":95})"), 422,
         R"({"title":"Unprocessable Content","status":422,"detail":"between 5 and 30",)"
         R"("pointer":"/wanted"})");
  expect(ask(app, "POST", "/readings", R"({"list":[{"room":3,"celsius":11.75}]})"), 204, "");
  expect(ask(app, "GET", "/rooms/3"), 200,
         R"({"id":3,"name":"cell","wanted":12,"measured":11.75})");
  std::println("{} wrong", wrong);
  return wrong == 0 ? 0 : 1;
}
// guide: end
