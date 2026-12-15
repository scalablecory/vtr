// hello.cpp: a REST API that builds as a Linux process, a bootable VM image and a twin.
#include <vtr/web/ipv6.hpp>
#include <vtr/web/log.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/ntp.hpp>

namespace web = vtr::web;

struct store {
  std::string_view items[3] = {"boot", "serve", "ship"};
};

std::string_view hello() { return "Hello from vtr!\n"; }

web::result<std::string_view, web::not_found_t> item(store& db, std::uint32_t id) {
  if (id < 3)
    return db.items[id];
  return web::not_found();
}

// The time from NTP (web::ntp below): 503, retry after the next poll, until it is set.
web::result<std::string_view, web::unavailable_t> now(web::wall_clock& clock, web::arena& arena) {
  if (const auto time = clock.now())
    return web::format_time(*time, arena);
  return web::unavailable(clock.next_poll_s());
}

// Failures: a vtr::failure, and an exception of the application's own. Each is a 500; with
// web::error_page passed to run (opt-in: it shows internals) the 500 is a page with the
// exception and the stack trace of its raise (noinline: the demo's trace names them).
[[gnu::noinline]] std::string_view fail() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
struct oops : std::exception {
  const char* what() const noexcept override { return "<oops> & \"why\""; }
};
[[gnu::noinline]] std::string_view fail_plain() { throw oops{}; }

using api = web::routes<web::get<"/", hello>, web::get<"/items/{id}", item>, web::get<"/now", now>,
                        web::get<"/ntp", web::time_status_page>, web::get<"/fail", fail>,
                        web::get<"/fail/plain", fail_plain>>;

int vtr::platform::app_main() noexcept {
  return web::run<api>(store{}, web::ntp("pool.ntp.org"), web::mdns("vtr"), web::ipv6{},
                       web::error_page{}, web::event_log{});
}
