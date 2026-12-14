// hello.cpp: a REST API that builds as a Linux process, a bootable VM image and a twin.
#include <vtr/web/app.hpp>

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

// The time, from the Date field of example.com's answer: 504 when DNS or the server
// does not answer in time, 502 when anything else fails.
web::handler_task<web::result<std::string_view, web::status_of<502>, web::status_of<504>>>
now(web::fetcher& net, web::arena& arena, vtr::io::cancel_token stop) {
  const auto got = co_await net.get("example.com", 80, "/", arena, stop);
  if (got.status == web::fetch_status::ok && !got.date.empty())
    co_return got.date;
  if (got.status == web::fetch_status::resolver_timeout ||
      got.status == web::fetch_status::timed_out)
    co_return web::status_of<504>{};
  co_return web::status_of<502>{};
}

using api = web::routes<web::get<"/", hello>, web::get<"/items/{id}", item>, web::get<"/now", now>>;

int vtr::platform::app_main() noexcept { return web::run<api>(store{}); }
