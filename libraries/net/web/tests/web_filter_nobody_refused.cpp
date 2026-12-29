// What a filter may not return (filters.hpp), one kind per VTR_CASE: a value that can also mean
// nobody, for which the handler would run, and a result that could not refuse. Each case
// from 1 on must not compile, with the diagnostic its CMake test expects (CMakeLists.txt):
// up to 19 inside a web::result, from 20 on as the filter's whole result. Case 0 compiles.
#include <any>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>

namespace web = vtr::web;

// As vtr-web-json's <vtr/web/json.hpp> has it.
struct vtr::web::problem {
  std::string_view detail, pointer;
};

namespace {
struct shop {};
struct customer {
  std::uint32_t id = 0;
};
using bearer = web::unauthorized_t<"Bearer">;

#if VTR_CASE == 0
using passed = customer;
#elif VTR_CASE == 1
using passed = std::optional<customer>;
#elif VTR_CASE == 2
using passed = std::unique_ptr<customer>;
#elif VTR_CASE == 3
using passed = std::shared_ptr<customer>;
#elif VTR_CASE == 4
using passed = const customer*;
#elif VTR_CASE == 5
using passed = bool;
#elif VTR_CASE == 6
using passed = std::expected<customer, int>;
#elif VTR_CASE == 7
using passed = vtr::task<customer>;
#elif VTR_CASE == 8
using passed = web::handler_task<customer>;
#elif VTR_CASE == 9
using passed = web::result<customer, bearer>;
#elif VTR_CASE == 10
using passed = web::problem;
#elif VTR_CASE == 11
using passed = web::created_with<customer>;
#elif VTR_CASE == 12
using passed = web::status;
#elif VTR_CASE == 13
using passed = std::vector<customer>;
#elif VTR_CASE == 14
using passed = std::variant<std::monostate, customer>;
#elif VTR_CASE == 15
using passed = std::pair<bool, customer>;
#elif VTR_CASE == 16
using passed = std::error_code;
#elif VTR_CASE == 17
using passed = std::any;
#elif VTR_CASE == 18 // which may be the end
using passed = std::vector<customer>::const_iterator;
#elif VTR_CASE == 19
using passed = web::not_found_t;
#endif

#if VTR_CASE == 0
web::result<passed, bearer> looks(shop&) { return web::unauthorized<"Bearer">(); }
#elif VTR_CASE <= 19
web::result<passed, bearer> looks(shop&);
#elif VTR_CASE == 20
std::optional<customer> looks(shop&);
#elif VTR_CASE == 21
std::unique_ptr<customer> looks(shop&);
#elif VTR_CASE == 22 // a coroutine that nobody would run
vtr::task<web::result<customer, bearer>> looks(shop&);
#elif VTR_CASE == 23
web::handler_task<std::optional<customer>> looks(shop&, web::arena&);
#elif VTR_CASE == 24 // somebody, whoever asks
customer looks(shop&);
#elif VTR_CASE == 25
bool looks(shop&);
#elif VTR_CASE == 26
web::problem looks(shop&);
#elif VTR_CASE == 27
const customer* looks(shop&);
#elif VTR_CASE == 28
void looks(shop&);
#elif VTR_CASE == 29
web::status looks(shop&);
#endif

std::string_view any() { return "x"; }
using table = web::routes<web::group<"/me", web::filter<looks>, web::get<"", any>>>;
} // namespace

static_assert(web::route_count<table> > 0);
