// hello_web_many: a test program of the Linux host with a connection limit past a thousand
// (web::connection_limit{LIMIT}), built for the Linux host only, so hello_web_many_linux
// (tests/many_linux_test.py) sees that many connections served at once: the ring's table,
// completion queue and buffers grow with them (decision 0124), and the one past the limit
// is answered 503.
#include <string_view>
#include <vtr/web/app.hpp>

namespace web = vtr::web;

namespace {

std::string_view hello() { return "Hello from vtr!\n"; }

using api = web::routes<web::get<"/", hello>>;

} // namespace

int vtr::platform::app_main() noexcept {
  // many_linux_test.py's LIMIT: change both.
  return web::run<api>(web::connection_limit{1200});
}
