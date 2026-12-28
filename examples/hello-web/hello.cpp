#include "colors.hpp"
#include <hello_web/dashboard.hpp>
#include <hello_web/dashboard_js.hpp>
#include <hello_web/log_js.hpp>
#include <hello_web/metrics_js.hpp>
#include <hello_web/waterfall_js.hpp>
#include <hello_web/zones_js.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/html.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/ipv6.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/link_local.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web/log.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/metrics.hpp>
#include <vtr/web/ntp.hpp>
#include <vtr/web/script.hpp>
#include <vtr/web/stability.hpp>
#include <vtr/web/style.hpp>
#include <vtr/web/time_json.hpp>
#include <vtr/web/zoned_display.hpp>

namespace web = vtr::web;

struct item {
  std::optional<std::uint32_t> id;
  vtr::json::bounded<char, 32> name;
  static constexpr auto json = vtr::json::fields("id", &item::id, "name", &item::name);
};

struct store {
  item items[8] = {{0, "boot"}, {1, "serve"}, {2, "ship"}};
  std::uint32_t count = 3;
};

std::string_view hello() {
  return "Hello from vtr!\n";
}

web::html dashboard() {
  return {hello_web::dashboard};
}

web::style theme() {
  return {hello_web::theme_css};
}

web::script dashboard_panel() {
  return {hello_web::dashboard_js};
}

web::script metrics_panel() {
  return {hello_web::metrics_js};
}

web::script log_panel() {
  return {hello_web::log_js};
}

web::script waterfall_panel() {
  return {hello_web::waterfall_js};
}

web::script zones_panel() {
  return {hello_web::zones_js};
}

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}

std::span<const item> list(store& db) {
  return {db.items, db.count};
}

web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted) {
  if (db.count == 8)
    return web::insufficient_storage();
  posted.id = db.count;
  return web::created(db.items[db.count++] = posted);
}

web::result<web::time_reading, web::unavailable_t> now(web::wall_clock& clock) {
  if (const auto time = clock.now())
    return web::reading(*time);
  return web::unavailable(clock.next_poll_s());
}

[[gnu::noinline]] void take(store& db, std::uint32_t n) {
  if (n > db.count)
    vtr::raise<vtr::state_conflict>(vtr::errc::out_of_range);
  db.count -= n;
}

vtr::task<void> ship(store& db) {
  take(db, 9);
  co_return;
}

struct order_failed : std::exception {
  const char* what() const noexcept override { return "the order could not ship"; }
};

web::handler_task<std::string_view> fail(store& db, web::arena&) {
  try {
    co_await ship(db);
  } catch (const vtr::state_conflict&) {
    std::throw_with_nested(order_failed{});
  }
  co_return "shipped\n";
}

struct oops : std::exception {
  const char* what() const noexcept override { return "<oops> & \"why\""; }
};

std::string_view fail_plain() {
  throw oops{};
}

using api = web::routes<
  web::get<"/", hello, web::accepts<"text/plain">>,
  web::get<"/", dashboard, web::accepts<"text/html">>,
  web::get<"/theme.css", theme>,
  web::get<"/dashboard.js", dashboard_panel>,
  web::get<"/items/{id}", find>,
  web::get<"/items", list>,
  web::post<"/items", add>,
  web::get<"/now", now>,
  web::get<"/ntp", web::time_status_page, web::accepts<"text/plain">>,
  web::get<"/ntp", web::time_status_json, web::accepts<"application/json">>,
  web::get<"/stability", web::stability_json>,
  web::get<"/metrics", web::metrics_json>,
  web::get<"/metrics.js", metrics_panel>,
  web::events<"/log", web::log_stream>,
  web::get<"/log.js", log_panel>,
  web::get<"/waterfall.js", waterfall_panel>,
  web::get<"/zones.js", zones_panel>,
  web::get<"/cert", web::tls_identity_page>,
  web::get<"/fail", fail>,
  web::get<"/fail/plain", fail_plain>
>;

int vtr::platform::app_main() noexcept {
  return web::run<api>(
    store{},
    web::tls_identity{},
    web::https{},
    web::h2{},
    web::h3{},
    web::ntp("pool.ntp.org", {.local = "time.home.arpa"}),
    web::stability{},
    web::metrics{},
    web::mdns("vtr"),
    web::ipv6{},
    web::link_local{},
    web::error_page{},
    web::event_log_levels{}.with(vtr::log::cat::ntp, vtr::log::level::debug),
    web::live_log{.records = 128},
    web::zoned_display{hello_web::display_look}
  );
}
