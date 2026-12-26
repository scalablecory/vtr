// hello_sourceless: a route that fails, with the error page compiled without the
// application's source lines (web::error_page_without_source, decision 0105). Its footprint
// gate and no_source_test.py prove that neither a line of this file nor the code that would
// show one is in the program; the page still names each call's file and line.
#include <string_view>
#include <vtr/web/app.hpp>

namespace web = vtr::web;

namespace {

struct no_state {};

std::string_view fail() {
  vtr::raise<vtr::state_conflict>(vtr::errc::out_of_range); // no_source_test.py's STATEMENT
}

using api = web::routes<web::get<"/", fail>>;

} // namespace

int vtr::platform::app_main() noexcept {
  return web::run<api>(no_state{}, web::error_page_without_source{});
}
