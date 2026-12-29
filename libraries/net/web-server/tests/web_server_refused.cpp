// Calls of web::serve that must not compile, one for each VTR_CASE from 1 on; case 0 compiles
// (web_server_refused_N in CMakeLists.txt, which has the texts).
#include <string_view>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct house {};
std::string_view porch(const house&) { return "off\n"; }
struct api : web::routes<web::get<"/porch", porch>> {};

struct one_form {
  std::string_view answer_refusal(const web::refused&) const noexcept { return "no"; }
};
struct another_form : one_form {};
struct form_that_throws {
  std::string_view answer_refusal(const web::refused&) const { return "no"; }
};
struct form_that_writes {
  void answer_refusal(const web::refused&, http::response&) const noexcept {}
};

task<void> program(net::testing::made_up_network& net, house& home, io::cancel_source& stop);
task<void> program(net::testing::made_up_network& net, house& home, io::cancel_source& stop) {
#if VTR_CASE == 0
  co_await web::serve<api>(net, home, web::port{80}, web::limits{}, web::times{}, web::https{},
                           web::called{"a.example", "b.example"}, stop.token());
  co_await web::serve<api>(net, home, web::from_everywhere{}, web::https{}, web::password{});
  co_await web::serve<api>(net, home, web::from_everywhere{}, web::password_over_http{});
  co_await web::serve<api>(net, home, web::at{"[2001:db8::7]:443"}, web::https{}, web::password{});
  const one_form refusals;
  co_await web::serve<api>(net, home, refusals);
  co_await web::serve<api>(net, home, web::password{}); // for this machine alone
#elif VTR_CASE == 1                                     // the source for its token
  co_await web::serve<api>(net, home, stop);
#elif VTR_CASE == 2                                     // a number for a port
  int port = 80;
  co_await web::serve<api>(net, home, port);
#elif VTR_CASE == 3
  co_await web::serve<api>(net, home, web::port{80}, web::port{81});
#elif VTR_CASE == 4
  co_await web::serve<api>(net, home, web::called{"a.example"}, web::called{"b.example", "c"});
#elif VTR_CASE == 5
  co_await web::serve<api>(net, home, web::https{},
                           web::https{.credentials = web::kept_in("house.key")});
#elif VTR_CASE == 6
  const auto one = web::tells{[](std::string_view) noexcept {}};
  const auto other = web::tells{[](std::string_view) noexcept {}};
  co_await web::serve<api>(net, home, one, other);
#elif VTR_CASE == 7
  co_await web::serve<api>(net, home, web::found_as{"lamp"});
#elif VTR_CASE == 8
  co_await web::serve<api>(net, home, web::from_everywhere{}, web::found_as{"lamp"},
                           web::found_as{"light"});
#elif VTR_CASE == 9
  co_await web::serve<api>(net, home, web::from_everywhere{}, web::password{});
#elif VTR_CASE == 10
  co_await web::serve<api>(net, home, web::password{}, web::password_over_http{});
#elif VTR_CASE == 11 // it may throw, for all that it says
  form_that_throws throws;
  co_await web::serve<api>(net, home, throws);
#elif VTR_CASE == 12 // it writes, as answer_failure does
  form_that_writes writes;
  co_await web::serve<api>(net, home, writes);
#elif VTR_CASE == 13
  const one_form one;
  const another_form another;
  co_await web::serve<api>(net, home, one, another);
#elif VTR_CASE == 14
  co_await web::serve<api>(net, home, web::at{"192.0.2.7:80"}, web::port{80});
#elif VTR_CASE == 15
  co_await web::serve<api>(net, home, web::from_everywhere{}, web::at{"192.0.2.7:80"});
#elif VTR_CASE == 16 // no port
  co_await web::serve<api>(net, home, web::at{"192.0.2.7"});
#elif VTR_CASE == 17
  co_await web::serve<api>(net, home, web::at{"192.0.2.7:80"}, web::found_as{"lamp"});
#elif VTR_CASE == 18
  co_await web::serve<api>(net, home, web::at{"192.0.2.7:80"}, web::password{});
#endif
}
