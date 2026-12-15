#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/ipv6.hpp>
#include <vtr/web/log.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/ntp.hpp>

namespace web = vtr::web;

struct store {
  std::string_view items[3] = {"boot", "serve", "ship"};
};

std::string_view hello() {
  return "Hello from vtr!\n";
}

web::result<std::string_view, web::not_found_t> item(store& db, std::uint32_t id) {
  if (id < 3)
    return db.items[id];
  return web::not_found();
}

web::result<std::string_view, web::unavailable_t> now(web::wall_clock& clock, web::arena& arena) {
  if (const auto time = clock.now())
    return web::format_time(*time, arena);
  return web::unavailable(clock.next_poll_s());
}

[[gnu::noinline]] std::string_view fail() {
  vtr::raise<vtr::state_conflict>(vtr::errc::closed);
}

struct oops : std::exception {
  const char* what() const noexcept override { return "<oops> & \"why\""; }
};

[[gnu::noinline]] std::string_view fail_plain() {
  throw oops{};
}

using api = web::routes<
  web::get<"/", hello>,
  web::get<"/items/{id}", item>,
  web::get<"/now", now>,
  web::get<"/ntp", web::time_status_page>,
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
    web::ntp("pool.ntp.org"),
    web::mdns("vtr"),
    web::ipv6{},
    web::error_page{},
    web::event_log{}
  );
}
