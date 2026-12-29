// Tables that must not compile, one per VTR_CASE, each failing with the diagnostic its
// CMake test expects (CMakeLists.txt): case 0 is a valid table and must compile.
#include <cstdint>
#include <string_view>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>

namespace web = vtr::web;

namespace { // each case uses some of these
[[maybe_unused]] std::string_view any() { return "x"; }
[[maybe_unused]] std::string_view by_id(std::uint32_t) { return "x"; }
[[maybe_unused]] std::string_view by_signed(std::int32_t) { return "x"; }
[[maybe_unused]] std::string_view by_name(std::string_view) { return "x"; }
[[maybe_unused]] std::string_view by_flag(bool) { return "x"; }
} // namespace

#if VTR_CASE == 0
// Everything the rules allow: a literal beside captures, captures of disjoint kinds in one
// position, one route more specific everywhere, a catch-all below typed captures, an
// accepts group, predicates that exclude each other, other methods on one shape.
using table =
    web::routes<web::get<"/u/me", any>, web::get<"/u/{id}", by_id>, web::get<"/u/{on}/x", by_flag>,
                web::get<"/f/{rest...}", by_name>, web::get<"/f/{id}", by_id>,
                web::get<"/5/x", any>,
                web::get<"/{id}/{name}", [](std::uint32_t, std::string_view) { return "x"; }>,
                web::get<"/items", any, web::accepts<"application/json">>,
                web::get<"/items", any, web::accepts<"text/html">>,
                web::get<"/api", any, web::header<"x-v", "1">>,
                web::get<"/api", any, web::header<"x-v", "2">>, web::put<"/u/{id}", by_id>>;
#elif VTR_CASE == 1  // two routes with one shape and nothing between them
using table = web::routes<web::get<"/items", any>, web::get<"/items", any>>;
#elif VTR_CASE == 2  // the same, its captures named differently
using table = web::routes<web::get<"/u/{a}", by_name>, web::get<"/u/{b}", by_name>>;
#elif VTR_CASE == 3  // predicates that overlap: one route has none
using table = web::routes<web::get<"/api", any, web::header<"x-v", "1">>, web::get<"/api", any>>;
#elif VTR_CASE == 4  // predicates on different fields: a request can carry both
using table = web::routes<web::get<"/api", any, web::header<"x-a", "1">>,
                          web::get<"/api", any, web::header<"x-b", "1">>>;
#elif VTR_CASE == 5  // an accepts group naming one type twice
using table = web::routes<web::get<"/i", any, web::accepts<"text/html">>,
                          web::get<"/i", any, web::accepts<"text/html">>>;
#elif VTR_CASE == 6  // a route without accepts beside one with it
using table = web::routes<web::get<"/i", any, web::accepts<"text/html">>, web::get<"/i", any>>;
#elif VTR_CASE == 7  // an integer and a text capture in one position
using table = web::routes<web::get<"/u/{id}", by_id>, web::get<"/u/{name}", by_name>>;
#elif VTR_CASE == 8  // an unsigned and a signed capture in one position
using table = web::routes<web::get<"/u/{id}", by_id>, web::get<"/u/{n}", by_signed>>;
#elif VTR_CASE == 9  // each more specific at one segment: "5" beside {id}, {name} under "x"
using table = web::routes<web::get<"/5/{name}", by_name>, web::get<"/{id}/x", by_id>>;
#elif VTR_CASE == 10 // the same with a catch-all: "a" beside {name}, {rest...} against "b"
using table = web::routes<web::get<"/{name}/b", by_name>, web::get<"/a/{rest...}", by_name>>;
#elif VTR_CASE == 11 // a malformed pattern
using table = web::routes<web::get<"/a//b", any>>;
#elif VTR_CASE == 12 // a capture without a parameter
using table = web::routes<web::get<"/u/{id}", any>>;
#elif VTR_CASE == 13 // a catch-all that is not last
using table = web::routes<web::get<"/{rest...}/x", by_name>>;
#elif VTR_CASE == 14 // groups join into a duplicate
using table = web::routes<web::group<"/a", web::get<"/b", any>>, web::get<"/a/b", any>>;
#elif VTR_CASE == 15 // a catch-all crossing a longer route: "a" beside {x}, {rest...} under it
using table = web::routes<web::get<"/a/{rest...}", by_name>, web::get<"/{x}/b/c", by_name>>;
#elif VTR_CASE == 16 // two body limits on one route
using table = web::routes<web::post<"/a", any, web::json_limit<10>, web::json_limit<20>>>;
#elif VTR_CASE == 17 // a body limit on a route whose handler binds no body
using table = web::routes<web::post<"/a", any, web::json_limit<10>>>;
#elif VTR_CASE == 18 // the removed bare 401 form
using table = web::routes<web::get<"/a", any>>;
inline auto bare_401 = web::unauthorized();
#elif VTR_CASE == 19 // a 401 with no challenge
using table = web::routes<web::get<"/a", any>>;
inline auto empty_401 = web::unauthorized<"">();
#elif VTR_CASE == 20 // a status_of 401 without a challenge
using table = web::routes<web::get<"/a", any>>;
inline web::status_of<401> bare_401_status{};
#endif

static_assert(web::route_count<table> > 0);

int main() { return 0; }
