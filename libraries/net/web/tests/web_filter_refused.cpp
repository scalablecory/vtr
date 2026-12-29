// Tables with filters that must not compile (filters.hpp), one per VTR_CASE, each failing with
// the diagnostic its CMake test expects (CMakeLists.txt); case 0 keeps every rule and must
// compile. What they guard: what a handler takes as a filter's finding was found by that
// filter, for this request, and no route in its group is without it. What a filter may
// return is web_filter_nobody_refused.cpp's.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/web/bind.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>
#if VTR_CASE == 0 || VTR_CASE >= 14
#define VTR_WITH_ROUTER 1
#include <vtr/web/events.hpp>
#include <vtr/web/router.hpp>
#endif

namespace web = vtr::web;

namespace {
struct shop {};
struct person {
  std::uint32_t id = 0;
};
struct tenant {
  std::uint32_t id = 0;
};
struct customer {
  std::uint32_t id = 0;
  [[maybe_unused]] std::string_view show() const { return "x"; }
  [[maybe_unused]] std::string_view rename() { return "x"; }
  [[maybe_unused]] web::result<tenant, web::forbidden_t> rents() const { return tenant{id}; }
};
struct member : person {};
// A type that a body is read into, as web-json has it for one with json::fields.
struct order {
  std::uint32_t id = 0;
};
// Types that a path, a query or a field gives; the second one's conversion may throw.
struct token {
  std::uint32_t id = 0;
  static std::optional<token> from_text(std::string_view) noexcept { return token{}; }
};
struct loud {
  std::uint32_t id = 0;
  static std::optional<loud> from_text(std::string_view) { return loud{}; }
};
} // namespace

template <>
struct vtr::web::body_parameter<order> {
  static constexpr bool enabled = true;
};
template <>
struct vtr::web::body_parameter<person> {
  static constexpr bool enabled = true;
  static std::uint16_t read(const http::request&, http::response&, person&) noexcept { return 0; }
};

static_assert(web::body_parameter<order>::enabled && web::body_parameter<person>::enabled);

namespace { // each case uses some of these
using bearer = web::unauthorized_t<"Bearer">;
using customer_or_not = web::result<customer, bearer>;
[[maybe_unused]] customer_or_not who(shop&, const web::field<"authorization">&) {
  return web::unauthorized<"Bearer">();
}
[[maybe_unused]] customer_or_not who_else(shop&) { return customer{}; }
[[maybe_unused]] web::result<tenant, web::forbidden_t> whose(const customer& c) {
  return tenant{c.id};
}
[[maybe_unused]] std::string_view any() { return "x"; }
[[maybe_unused]] std::string_view hello(const customer&) { return "x"; }
[[maybe_unused]] std::string_view copied(customer) { return "x"; }
[[maybe_unused]] std::string_view both(const customer&, const tenant&, std::uint32_t) {
  return "x";
}
} // namespace

#if VTR_CASE == 0
using table =
    web::routes<web::get<"/open", any>,
                web::group<"/me", web::filter<who>, web::get<"", hello>, web::get<"/any", any>,
                           web::get<"/copy", copied>, web::get<"/show", &customer::show>,
                           web::group<"", web::filter<whose>, web::get<"/{id}", both>>>>;
#elif VTR_CASE == 1  // a body could give the handler a customer that nobody looked up
web::result<order, bearer> reads(shop&) { return order{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 2  // so could a path, a query or a field: a type with from_text ...
web::result<token, bearer> reads(shop&) { return token{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 3  // ... a number ...
web::result<std::uint32_t, bearer> reads(shop&) { return 1U; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 4  // ... and a text
web::result<std::string_view, bearer> reads(shop&) { return std::string_view("ann"); }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 5  // what handlers bind from the query already
web::result<web::query<"page", std::uint32_t>, bearer> reads(shop&) {
  return web::unauthorized<"Bearer">();
}
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 6  // what handlers bind from a field already
web::result<web::field<"authorization">, bearer> reads(shop&) {
  return web::unauthorized<"Bearer">();
}
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 7  // a query of a type that a filter passes, whose from_text may throw
web::result<loud, bearer> reads(shop&) { return web::unauthorized<"Bearer">(); }
using table = web::routes<
    web::get<"/open", [](web::query<"c", loud> q) -> std::string_view { return q.name; }>,
    web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 8  // the same as a required one
using table = web::routes<
    web::get<"/open", [](web::required_query<"c", loud> q) -> std::string_view { return q.name; }>>;
#elif VTR_CASE == 9  // a route before the filter, which looks as if it were open
using table =
    web::routes<web::group<"/me", web::get<"/open", any>, web::filter<who>, web::get<"", hello>>>;
#elif VTR_CASE == 10 // a filter with no group
using table = web::routes<web::filter<who>, web::get<"/me", hello>>;
#elif VTR_CASE == 11 // some of the prefix's captures
customer_or_not reads(std::uint32_t id) { return customer{id}; }
using table = web::routes<
    web::group<"/{shop}/{lamp}", web::filter<reads>,
               web::get<"", [](std::uint32_t, std::uint32_t) -> std::string_view { return ""; }>>>;
#elif VTR_CASE == 12 // the body, before anybody knows who sends it
customer_or_not reads(const order& o) { return customer{o.id}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::post<"", any>>>;
#elif VTR_CASE == 13 // the body's bytes
customer_or_not reads(web::body_bytes) { return customer{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::post<"", any>>>;
#elif VTR_CASE == 14 // a filter that takes the request
customer_or_not reads(const vtr::http::request&) { return customer{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 15 // a filter that writes the response itself
customer_or_not reads(vtr::http::response&) { return customer{}; }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 16 // an events route, which the server takes past the router's own call
vtr::task<void> tells(web::event_writer&) { co_return; }
using table = web::routes<
    web::group<"/me", web::filter<who>, web::group<"/x", web::events<"/events", tells>>>>;
#elif VTR_CASE == 17 // the program's own state has the type
#define VTR_STATE customer
using table = web::routes<web::group<"/me", web::filter<who>, web::get<"", hello>>>;
#elif VTR_CASE == 18 // two filters of one route pass the same type
using table = web::routes<
    web::group<"/me", web::filter<who>, web::group<"", web::filter<who_else>, web::get<"", any>>>>;
// A route or filter that is not behind the filter whose finding it takes: from 19 on.
#elif VTR_CASE == 19 // a route outside of the group
using table =
    web::routes<web::get<"/open", hello>, web::group<"/me", web::filter<who>, web::get<"", any>>>;
#elif VTR_CASE == 20 // a filter before the one that passes it
using table =
    web::routes<web::group<"/me", web::filter<whose>, web::filter<who>, web::get<"/{id}", both>>>;
#elif VTR_CASE == 21 // a group beside the filter's, below the same path
using table = web::routes<
    web::get<"/me/x", hello>,
    web::group<"/me", web::filter<who>, web::group<"/y", web::group<"/z", web::get<"", hello>>>>>;
#elif VTR_CASE == 22 // a copy of it
using table =
    web::routes<web::get<"/open", copied>, web::group<"/me", web::filter<who>, web::get<"", any>>>;
#elif VTR_CASE == 23 // its member function, called on a state object of the type
#define VTR_STATE customer
using table = web::routes<web::get<"/open", &customer::show>,
                          web::group<"/me", web::filter<who>, web::get<"", any>>>;
#elif VTR_CASE == 24 // an events route's function, with a state object of the type
#define VTR_STATE customer
vtr::task<void> tells(web::event_writer&, const customer&) { co_return; }
using table = web::routes<web::events<"/events", tells>,
                          web::group<"/me", web::filter<who>, web::get<"", any>>>;
// One that could change what was found, for those after it: from 25 on.
#elif VTR_CASE == 25 // a handler
using table =
    web::routes<web::group<"/me", web::filter<who>,
                           web::get<"", [](customer&) -> std::string_view { return ""; }>>>;
#elif VTR_CASE == 26 // a handler that takes it over
using table =
    web::routes<web::group<"/me", web::filter<who>,
                           web::get<"", [](customer&&) -> std::string_view { return ""; }>>>;
#elif VTR_CASE == 27 // a member function that is not const
using table = web::routes<web::group<"/me", web::filter<who>, web::get<"", &customer::rename>>>;
#elif VTR_CASE == 28 // the next filter
web::result<tenant, web::forbidden_t> reads(customer& c) { return tenant{c.id}; }
using table =
    web::routes<web::group<"/me", web::filter<who>, web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 29 // a body that is read into a base of what the filter found
web::result<member, bearer> reads(shop&) { return web::unauthorized<"Bearer">(); }
using table =
    web::routes<web::group<"/me", web::filter<reads>,
                           web::post<"", [](const person&) -> std::string_view { return ""; }>>>;
#elif VTR_CASE == 30 // a filter that is a member function, before the one that passes its object
#define VTR_STATE customer
using table = web::routes<
    web::group<"/me", web::filter<&customer::rents>, web::filter<who>, web::get<"", any>>>;
// Outcomes that refuse nobody: from 31 on.
#elif VTR_CASE == 31 // the answer of a handler that made something
web::result<customer, web::created_t> reads(shop&) { return web::created(); }
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#elif VTR_CASE == 32 // from a coroutine, the last status under 400
web::handler_task<web::result<customer, bearer, web::status_of<399>>> reads(shop&, web::arena&) {
  co_return web::status_of<399>();
}
using table = web::routes<web::group<"/me", web::filter<reads>, web::get<"", any>>>;
#endif

static_assert(web::route_count<table> > 0);

#ifdef VTR_WITH_ROUTER
#ifndef VTR_STATE
struct nothing {};
#define VTR_STATE nothing
#endif
// Instantiates the router's call over the table, as a server would.
[[maybe_unused]] static auto serve(web::router<table, shop, VTR_STATE>& r,
                                   const vtr::http::request& rq, vtr::http::response& rs) {
  return r(rq, rs);
}
#endif
