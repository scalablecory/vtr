// Tables with filters that must not compile (filters.hpp), one per VTR_CASE, each failing with
// the diagnostic its CMake test expects (CMakeLists.txt); case 0 keeps every rule and must
// compile. What they guard: what a handler takes as a filter's finding was found by that
// filter, for this request, and no route in its group is without it.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/web/bind.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>
#if VTR_CASE == 0 || VTR_CASE >= 19
#define VTR_WITH_ROUTER 1
#include <vtr/web/events.hpp>
#include <vtr/web/router.hpp>
#endif

namespace web = vtr::web;

namespace {
struct shop {};
struct customer {
  std::uint32_t id = 0;
};
struct tenant {
  std::uint32_t id = 0;
};
// A type that a body is read into, as web-json has it for one with json::fields.
struct order {
  std::uint32_t id = 0;
};
// A type that a path, a query or a field gives.
struct token {
  std::uint32_t id = 0;
  static std::optional<token> from_text(std::string_view) noexcept { return token{}; }
};
} // namespace

template <>
struct vtr::web::body_parameter<order> {
  static constexpr bool enabled = true;
};

namespace { // each case uses some of these
using bearer = web::unauthorized_t<"Bearer">;
[[maybe_unused]] web::result<customer, bearer> who(shop&, const web::field<"authorization">&) {
  return web::unauthorized<"Bearer">();
}
[[maybe_unused]] web::result<customer, bearer> who_else(shop&) { return customer{}; }
[[maybe_unused]] tenant whose(const customer& c) { return {c.id}; }
[[maybe_unused]] std::string_view any() { return "x"; }
[[maybe_unused]] std::string_view hello(const customer&) { return "x"; }
[[maybe_unused]] std::string_view both(const customer&, const tenant&, std::uint32_t) {
  return "x";
}
} // namespace

#if VTR_CASE == 0
using table =
    web::routes<web::get<"/open", any>,
                web::group<"/me", web::filter<who>, web::get<"", hello>, web::get<"/any", any>,
                           web::group<"", web::filter<whose>, web::get<"/{id}", both>>>>;
#elif VTR_CASE == 1  // a body could give the handler a customer that nobody looked up
web::result<order, bearer> reads(shop&) { return order{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 2  // so could a path, a query or a field: a type with from_text ...
web::result<token, bearer> reads(shop&) { return token{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 3  // ... a number ...
std::uint32_t reads(shop&) { return 1; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 4  // ... and a text
web::result<std::string_view, bearer> reads(shop&) { return std::string_view("ann"); }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 5  // what handlers bind from the query already
web::query<"page", std::uint32_t> reads(shop&) { return {}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 6  // what handlers bind from a field already
web::field<"authorization"> reads(shop&) { return {}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 7  // a yes or no, which nobody has to look at
bool reads(shop&) { return false; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 8  // nothing: it cannot refuse
void reads(shop&) {}
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 9  // an outcome alone: it cannot pass
web::status reads(shop&) { return {403}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 10 // a route outside of the group takes what the filter passes
using table =
    web::routes<web::get<"/open", hello>, web::group<"/me", web::filter<who>, web::get<"", any>>>;
#elif VTR_CASE == 11 // a filter takes what one behind it passes
using table =
    web::routes<web::group<"/me", web::filter<whose>, web::filter<who>, web::get<"/{id}", both>>>;
#elif VTR_CASE == 12 // two filters of one route pass the same type
using table = web::routes<
    web::group<"/me", web::filter<who>, web::group<"", web::filter<who_else>, web::get<"", any>>>>;
#elif VTR_CASE == 13 // a route before the filter, which looks as if it were open
using table =
    web::routes<web::group<"/me", web::get<"/open", any>, web::filter<who>, web::get<"", hello>>>;
#elif VTR_CASE == 14 // a filter with no group
using table = web::routes<web::filter<who>, web::get<"/me", hello>>;
#elif VTR_CASE == 15 // some of the prefix's captures
customer reads(std::uint32_t id) { return {id}; }
using table = web::routes<
    web::group<"/{shop}/{lamp}", web::filter<reads>,
               web::get<"", [](std::uint32_t, std::uint32_t) -> std::string_view { return ""; }>>>;
#elif VTR_CASE == 16 // the body, before anybody knows who sends it
customer reads(const order& o) { return {o.id}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::post<"", any>>>;
#elif VTR_CASE == 17 // the body's bytes
customer reads(web::body_bytes) { return {}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::post<"", any>>>;
#elif VTR_CASE == 18 // a group in a group with a filter: its routes too
using table = web::routes<
    web::get<"/me/x", hello>,
    web::group<"/me", web::filter<who>, web::group<"/y", web::group<"/z", web::get<"", hello>>>>>;
#elif VTR_CASE == 19 // a filter that takes the request
customer reads(const vtr::http::request&) { return {}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 20 // a filter that writes the response itself
customer reads(vtr::http::response&) { return {}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 21 // a handler that takes the customer by value, as it would a body
using table =
    web::routes<web::group<"/me", web::filter<who>,
                           web::get<"", [](customer) -> std::string_view { return ""; }>>>;
#elif VTR_CASE == 22 // an events route, which the server takes past the router's own call
vtr::task<void> tells(web::event_writer&) { co_return; }
using table = web::routes<
    web::group<"/me", web::filter<who>, web::group<"/x", web::events<"/events", tells>>>>;
#endif

static_assert(web::route_count<table> > 0);

#ifdef VTR_WITH_ROUTER
// Instantiates the router's call over the table, as a server would.
[[maybe_unused]] static auto serve(web::router<table, shop>& r, const vtr::http::request& rq,
                                   vtr::http::response& rs) {
  return r(rq, rs);
}
#endif

int main() { return 0; }
