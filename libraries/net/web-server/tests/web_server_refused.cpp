// Calls of web::serve that must not compile, one for each VTR_CASE from 1 on; case 0 compiles
// (web_server_refused_N in CMakeLists.txt, which has the texts).
#include <optional>
#include <string_view>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct house {};
std::string_view porch(const house&) { return "off\n"; }
task<void> news(web::event_writer&, const house&);
struct api : web::routes<web::get<"/porch", porch>, web::events<"/news", news>> {};
void light(house&);
struct changing_api : web::routes<web::put<"/porch", light>> {};
struct guest {
  int number = 0;
};
web::result<guest, web::forbidden_t> lets_in(house&);
struct filtered_api : web::routes<web::group<"", web::filter<lets_in>, web::get<"/porch", porch>>> {
};

// The last request's bytes, kept with its arena.
struct last {
  std::optional<alloc::arena> of;
  std::string_view text;
};
using all_last = sync::guarded<last>;
std::string_view keep(all_last&) { return "kept"; }
struct keeping_api : web::routes<web::get<"/keep", keep>> {};
house of_the_program;
struct last_body {
  int count = 0;
  http::retained of;
};
using all_bodies = sync::guarded<last_body>;
std::string_view keep_body(all_bodies&) { return "kept"; }
struct body_api : web::routes<web::get<"/keep", keep_body>> {};

// On every core, with an object that all have, and with one that each core makes.
void on_all(net::testing::made_up_cores& cores, const house& home);
void on_all(net::testing::made_up_cores& cores, const house& home) {
#if VTR_CASE == 0
  cores.run([](auto& net, auto& given) { return web::serve<api>(net, given); }, home);
#elif VTR_CASE == 11
  cores.run(
      [](auto& net, auto&) -> task<void> {
        house own;
        co_await web::serve<api>(net, own);
      },
      home);
#elif VTR_CASE == 12
  cores.run([](auto& net, auto& given) { return web::serve<changing_api>(net, given); }, home);
#elif VTR_CASE == 13
  cores.run([](auto& net, auto& given) { return web::serve<filtered_api>(net, given); }, home);
#elif VTR_CASE == 14
  all_last all;
  cores.run([](auto& net, auto& given) { return web::serve<keeping_api>(net, given); }, all);
#elif VTR_CASE == 15
  cores.run([](auto& net, auto&) { return web::serve<api>(net, of_the_program); }, home);
#elif VTR_CASE == 16
  all_bodies all;
  cores.run([](auto& net, auto& given) { return web::serve<body_api>(net, given); }, all);
#elif VTR_CASE == 28 // as case 27, for a call of a network of several cores
  cores.run(
      []<class Network>(Network&, auto& given) {
        struct forgetful : Network {
          void bind_beside();
        };
        forgetful* around = nullptr;
        return web::serve<api>(*around, given, web::https{}, web::h3{});
      },
      home);
#else
  (void)cores, (void)home;
#endif
}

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
  co_await web::serve<api>(net, home, web::https{}, web::h3{});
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
#elif VTR_CASE == 17 // it may throw, for all that it says
  form_that_throws throws;
  co_await web::serve<api>(net, home, throws);
#elif VTR_CASE == 18 // it writes, as answer_failure does
  form_that_writes writes;
  co_await web::serve<api>(net, home, writes);
#elif VTR_CASE == 19
  const one_form one;
  const another_form another;
  co_await web::serve<api>(net, home, one, another);
#elif VTR_CASE == 20
  co_await web::serve<api>(net, home, web::at{"192.0.2.7:80"}, web::port{80});
#elif VTR_CASE == 21
  co_await web::serve<api>(net, home, web::from_everywhere{}, web::at{"192.0.2.7:80"});
#elif VTR_CASE == 22 // no port
  co_await web::serve<api>(net, home, web::at{"192.0.2.7"});
#elif VTR_CASE == 23
  co_await web::serve<api>(net, home, web::at{"192.0.2.7:80"}, web::found_as{"lamp"});
#elif VTR_CASE == 24
  co_await web::serve<api>(net, home, web::at{"192.0.2.7:80"}, web::password{});
#elif VTR_CASE == 25
  co_await web::serve<api>(net, home, web::h3{});
#elif VTR_CASE == 26
  co_await web::serve<api>(net, home, web::https{}, web::h3{}, web::h3{});
#elif VTR_CASE == 27 // a class around a network that does not pass the call on
  struct forgetful : net::testing::made_up_network {
    void hold_datagrams();
  } around;
  co_await web::serve<api>(around, home, web::https{}, web::h3{});
#else
  (void)net, (void)home, (void)stop;
  co_return;
#endif
}
