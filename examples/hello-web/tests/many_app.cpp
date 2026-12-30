// hello_web_many: a test program of the Linux host that names no connection limit, built for
// the Linux host only, so hello_web_many_linux (tests/many_linux_test.py) sees what decides
// then how many connections it serves at once: its descriptors, and no number of the host's
// (decision 0124).
#include <string_view>
#include <vtr/web/app.hpp>

namespace web = vtr::web;

namespace {

std::string_view hello() { return "Hello from vtr!\n"; }

using api = web::routes<web::get<"/", hello>>;

} // namespace

int vtr::platform::app_main() noexcept { return web::run<api>(); }
