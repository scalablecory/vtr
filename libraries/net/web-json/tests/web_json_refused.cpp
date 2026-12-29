// A body parameter only on a POST, PUT or PATCH route, and one per handler (bind.hpp); a
// check() that would not be asked (json.hpp); web::testing::ask of a coroutine (ask.hpp): one
// refusal per VTR_CASE, each failing with the diagnostic its CMake test expects
// (CMakeLists.txt); case 0 must compile.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/testing/ask.hpp>

namespace http = vtr::http;
namespace web = vtr::web;

namespace {
struct item {
  std::uint32_t id = 0;
  static constexpr auto json = vtr::json::fields("id", &item::id);
};

[[maybe_unused]] std::string_view one(const item& posted) { return posted.id == 0 ? "a" : "b"; }
[[maybe_unused]] std::string_view two(const item& a, item b) { return a.id == b.id ? "a" : "b"; }

#if VTR_CASE == 0
using table = web::routes<web::post<"/", one>, web::put<"/p", one>, web::patch<"/q", one>>;
#elif VTR_CASE == 1
using table = web::routes<web::get<"/", one>>;
#elif VTR_CASE == 2
using table = web::routes<web::post<"/", two>>;
#elif VTR_CASE == 3 // a check() that could not be asked
struct unasked {
  std::uint32_t id = 0;
  static constexpr auto json = vtr::json::fields("id", &unasked::id);
  std::optional<web::problem> check() { return std::nullopt; }
};
std::string_view take(const unasked& posted) { return posted.id == 0 ? "a" : "b"; }
using table = web::routes<web::post<"/", take>>;
#elif VTR_CASE == 5 // a check() of another form
struct says_no {
  std::uint32_t id = 0;
  static constexpr auto json = vtr::json::fields("id", &says_no::id);
  bool check() const { return false; }
};
std::string_view take(const says_no& posted) { return posted.id == 0 ? "a" : "b"; }
using table = web::routes<web::post<"/", take>>;
#elif VTR_CASE == 6 // a check() inside of a body that has none
struct inside {
  std::uint32_t id = 0;
  static constexpr auto json = vtr::json::fields("id", &inside::id);
  std::optional<web::problem> check() const { return std::nullopt; }
};
struct outside {
  std::optional<vtr::json::bounded<inside, 2>> list;
  static constexpr auto json = vtr::json::fields("list", &outside::list);
};
std::string_view take(const outside& posted) { return posted.list ? "a" : "b"; }
using table = web::routes<web::post<"/", take>>;
#elif VTR_CASE == 4 // ask() of a handler that answers later
web::handler_task<std::string_view> later(web::arena&) { co_return "a"; }
using table = web::routes<web::get<"/", later>>;
#elif VTR_CASE == 7 // ask() behind a filter that answers later
web::handler_task<web::result<item, web::forbidden_t>> later(web::arena&) {
  co_return web::forbidden();
}
std::string_view hello() { return "a"; }
using table = web::routes<web::group<"", web::filter<later>, web::get<"/", hello>>>;
#endif
} // namespace

#if VTR_CASE == 4 || VTR_CASE == 7
int status() {
  web::router<table> r;
  return web::testing::ask(r, "GET", "/").status;
}
#endif

void serve(const http::request& rq, http::response& rs) {
  web::router<table> r;
  (void)r(rq, rs);
}
