// A test of lamps.hpp's routes without a server or a network: each request goes to the
// router by a call, and its answer comes back as text. Exits 1 when an answer is wrong.
#include "lamps.hpp"
#include <print>
#include <string_view>
#include <vtr/web/testing/ask.hpp>

// guide: test
int wrong = 0;

void expect(const web::testing::answer& got, int status, std::string_view body) {
  const bool right = got.status == status && got.body == body;
  std::println("{} {} {}", right ? "ok   " : "WRONG", got.status,
               std::string_view(got.body).substr(0, got.body.find('\n')));
  wrong += !right;
}

int main() {
  house home;
  web::router<lamp_api, house> app(home);
  expect(web::testing::ask(app, "GET", "/lamps"), 200, "hall: off\nkitchen: off\nporch: off\n");
  expect(web::testing::ask(app, "POST", "/lamps/2/on"), 200, "on\n");
  expect(web::testing::ask(app, "POST", "/lamps/2/on"), 200, "on\n"); // twice: one change
  expect(web::testing::ask(app, "GET", "/lamps/2"), 200, "on\n");
  expect(web::testing::ask(app, "GET", "/lamps?lit=true"), 200, "porch: on\n");
  // A query value that does not convert takes its default: every lamp.
  expect(web::testing::ask(app, "GET", "/lamps?lit=yes"), 200,
         "hall: off\nkitchen: off\nporch: on\n");
  expect(web::testing::ask(app, "GET", "/lamps/3"), 404, "Not Found\n");
  // Digits that do not fit the parameter's type: the route matched, its capture did not.
  expect(web::testing::ask(app, "GET", "/lamps/4294967296"), 400, "Bad Request\n");
  std::println("changes: {}", home.changes);
  wrong += home.changes != 1;
  return wrong == 0 ? 0 : 1;
}
// guide: end
