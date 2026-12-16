// A coroutine handler's rules (handler_task.hpp, decision 0102): one broken per VTR_CASE,
// each failing with the diagnostic its CMake test expects (CMakeLists.txt); case 0, a
// handler that keeps every rule, must compile.
//   1: no web::arena& or const http::request& to hold its frame;
//   2: a capture by reference (the frame would keep a reference to the router's local);
//   3: a query by reference (likewise).
#include <cstdint>
#include <string_view>
#include <vtr/web/router.hpp>

namespace http = vtr::http;
namespace web = vtr::web;

namespace {
#if VTR_CASE == 0
[[maybe_unused]] web::handler_task<std::string_view>
coro_handle(web::arena& arena, std::uint32_t id, web::query<"n", unsigned, 3> n) {
  (void)arena;
  co_return id + n.value == 0 ? "zero" : "some";
}
#elif VTR_CASE == 1
[[maybe_unused]] web::handler_task<std::string_view> coro_handle(std::uint32_t id) {
  co_return id == 0 ? "zero" : "some";
}
#elif VTR_CASE == 2
[[maybe_unused]] web::handler_task<std::string_view> coro_handle(web::arena& arena,
                                                                 const std::uint32_t& id) {
  (void)arena;
  co_return id == 0 ? "zero" : "some";
}
#elif VTR_CASE == 3
[[maybe_unused]] web::handler_task<std::string_view>
coro_handle(web::arena& arena, std::uint32_t id, const web::query<"n", unsigned, 3>& n) {
  (void)arena;
  co_return id + n.value == 0 ? "zero" : "some";
}
#endif

using coro_table = web::routes<web::get<"/{id}", coro_handle>>;

// Instantiates the router's call over the table, as a server would.
[[maybe_unused]] web::awaited_response coro_serve(web::router<coro_table>& r,
                                                  const http::request& rq, http::response& rs) {
  return r(rq, rs);
}
} // namespace
