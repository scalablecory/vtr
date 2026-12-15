// A body parameter only on a POST, PUT or PATCH route, and one per handler (bind.hpp): one
// refusal per VTR_CASE, each failing with the diagnostic its CMake test expects
// (CMakeLists.txt); case 0 must compile.
#include <cstdint>
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>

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
#endif
} // namespace

void serve(const http::request& rq, http::response& rs) {
  web::router<table> r;
  (void)r(rq, rs);
}
