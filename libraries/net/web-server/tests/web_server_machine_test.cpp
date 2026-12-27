// web::found_as on a machine without an operating system: net::machine on the office's cable.
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/serve.hpp>

#include <string>
#include <string_view>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/routes.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

struct house {};
std::string_view porch(const house&) { return "off\n"; }
struct lamp_api : web::routes<web::get<"/porch", porch>> {};

struct machine_with_lamp {
  net::testing::office office{1};
  net::testing::office_board board{office};
  net::machine<net::testing::pluggable_card> net{board};
  house home;
  io::cancel_source stop;
  std::vector<std::string> told;
};

task<void> serve(machine_with_lamp& on) {
  const auto hears = [&on](std::string_view text) noexcept { on.told.emplace_back(text); };
  co_await web::serve<lamp_api>(on.net, on.home, web::port{80}, web::found_as{"lamp"},
                                web::tells{hears}, on.stop.token());
}

unsigned count(const machine_with_lamp& on, std::string_view line) {
  unsigned times = 0;
  for (const std::string& each : on.told)
    times += each == line ? 1u : 0u;
  return times;
}

constexpr std::string_view named = "serving on http://lamp.local/porch";

task<void> program(machine_with_lamp& on) {
  on.net.loop().spawn(serve(on));
  co_await on.net.loop().sleep_for(30_s);
  CHECK_EQ(count(on, named), 1u);
  on.stop.request_cancel();
  co_await on.net.loop().sleep_for(3_s);
}

task<void> program_that_keeps_the_port(machine_with_lamp& on) {
  auto kept = on.net.bind({{}, mdns::port});
  on.net.loop().spawn(serve(on));
  co_await on.net.loop().sleep_for(1_min);
  REQUIRE(on.told.size() == 2); // once why there is no name, and where it serves
  CHECK_EQ(on.told[0], "no name lamp.local: this program has UDP port 5353 open itself");
  CHECK_EQ(on.told[1], "serving on http://10.0.0.50:80/porch");
  auto caller = co_await on.net.connect({io::ipv6_address::loopback(), 80});
  CHECK(caller.has_value());
  kept.close();
  co_await on.net.loop().sleep_for(30_s);
  CHECK_EQ(count(on, named), 1u);
  on.stop.request_cancel();
  co_await on.net.loop().sleep_for(3_s);
}

} // namespace

TEST_CASE("web server machine: it has its name on a machine without an operating system") {
  machine_with_lamp here;
  net::run(here.net, [&](auto&) { return program(here); });
}

TEST_CASE("web server machine: a program that has the port of names itself is told, and served") {
  machine_with_lamp here;
  net::run(here.net, [&](auto&) { return program_that_keeps_the_port(here); });
}
