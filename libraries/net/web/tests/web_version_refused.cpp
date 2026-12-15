// A handler names no HTTP version (decision 0108 item 13): one per VTR_CASE, each failing
// with the diagnostic its CMake test expects (CMakeLists.txt); case 0, the version-neutral
// handler, must compile.
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/web/router.hpp>

namespace http = vtr::http;
namespace web = vtr::web;

namespace {
// A request type of another version's own, derived from http::request as http2::response is
// from http::response.
struct versioned_request : http::request {
  using http::request::request;
};

#if VTR_CASE == 0
[[maybe_unused]] std::string_view handle(const http::request& rq, http::response& rs) {
  (void)rs;
  return rq.path();
}
#elif VTR_CASE == 1
[[maybe_unused]] std::string_view handle(const http::request& rq, vtr::http2::response& rs) {
  (void)rs;
  return rq.path();
}
#elif VTR_CASE == 2
[[maybe_unused]] std::string_view handle(const versioned_request& rq) { return rq.path(); }
#endif

using table = web::routes<web::get<"/", handle>>;
} // namespace

void serve(const http::request& rq, http::response& rs) {
  web::router<table> r;
  (void)r(rq, rs);
}
