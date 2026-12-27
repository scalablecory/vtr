// The fridge's report on networks that exist only here: a made-up one, where the test plays the
// web server, and a computer without an operating system on the cable of an office, where the
// address, the names and the cable are played too. Neither takes time.
#include "../home.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

std::vector<std::string> shown; // what the display has said since the last clear()
void display(std::string_view line) { shown.emplace_back(line); }

// The fridge, for this long.
task<void> report_for(auto& net, fridge& inside, time::duration span) {
  io::cancel_source enough;
  const exec::executor::deadline limit(net.loop(), enough, net.loop().now() + span);
  co_await report(net, inside, enough.token());
}

// The web server that the reports go to, on a machine of the office: it keeps the bodies.
task<void> take_reports(net::stack& at, std::uint16_t port, std::vector<std::string>& bodies,
                        io::cancel_token stop) {
  auto door = at.tcp6_listen(port);
  while (true) {
    auto guest = co_await door.accept(stop);
    if (!guest)
      co_return;
    std::string heard;
    std::array<std::byte, 512> room;
    while (heard.find("\r\n\r\n") == std::string::npos || !heard.ends_with(".0")) {
      const auto got = co_await guest->read(lease::borrow(room), stop);
      if (!got.status || *got.status == 0)
        break;
      heard.append(reinterpret_cast<const char*>(room.data()), *got.status);
      if (const auto body = heard.find("\r\n\r\n");
          body != std::string::npos && heard.size() >= body + 7)
        break;
    }
    bodies.push_back(heard.substr(heard.size() < 3 ? 0 : heard.size() - 3));
    constexpr std::string_view answer =
        "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    std::copy_n(reinterpret_cast<const std::byte*>(answer.data()), answer.size(), room.data());
    lease out = lease::borrow(room);
    out.commit(answer.size());
    (void)co_await guest->write(std::move(out), stop, io::write_option::flush);
  }
}

} // namespace

TEST_CASE("fridge: it reports every ten seconds, and shows what went wrong") {
  shown.clear();
  net::testing::made_up_network net;
  web::testing::server lab(net, "http://lab.example");
  fridge inside(display);
  lab.answer("/fridges/3", "");
  net::run(net, [&](auto& on) { return report_for(on, inside, 25_s); });
  CHECK(shown == std::vector<std::string>{"sent", "sent", "sent"});
  const auto came = lab.requests();
  REQUIRE(came.size() == 3);
  CHECK_EQ(came[0].method, "POST");
  CHECK_EQ(came[0].body, "4.0");
  CHECK_EQ(came[1].body, "4.3");

  shown.clear();
  lab.answer("/fridges/3", "", 503);
  net::run(net, [&](auto& on) { return report_for(on, inside, 5_s); });
  lab.refuse_connections();
  net::run(net, [&](auto& on) { return report_for(on, inside, 5_s); });
  REQUIRE(shown.size() == 2);
  CHECK(shown[0] != "sent");
  CHECK(shown[1] != "sent");
  CHECK(shown[0] != shown[1]);
}

TEST_CASE("fridge: on a computer of its own it reports by name, and says when the cable is out") {
  shown.clear();
  net::testing::office office;
  office.name_server.hosts[1] = {.name = "lab.example", .address = net::testing::addr(77)};
  io::cancel_source close;
  std::vector<std::string> bodies;
  office.loop.spawn(take_reports(office.add_machine(77), 80, bodies, close.token()));
  net::testing::office_board board(office);
  net::machine net(board, {.hostname = "fridge-3"});
  fridge inside(display);
  net::run(net, [&](auto& on) { return report_for(on, inside, 15_s); });
  CHECK(shown == std::vector<std::string>{"sent", "sent"});
  CHECK(bodies == std::vector<std::string>{"4.0", "4.3"});

  shown.clear();
  net.card().unplug();
  net::run(net, [&](auto& on) { return report_for(on, inside, 15_s); });
  REQUIRE(shown.size() == 1);
  CHECK_EQ(shown[0], "this machine has no link: no cable is plugged in, or its other end is off");
  office.finish(close);
}

namespace {

// An evening in the house: its computer is switched on, and off again.
struct evening {
  net::testing::office& house;
  std::vector<std::string> bodies{};
  std::vector<std::string> before{}, with_hub{}, after{}; // what the display said

  task<void> pass(exec::executor& loop, io::cancel_source& over) {
    co_await loop.sleep_for(15_s);
    before = std::exchange(shown, {});
    auto& hub = house.add_neighbor(
        "house", {.instance = "The house", .type = "_home-assistant._tcp", .port = 8123});
    io::cancel_source close;
    house.loop.spawn(take_reports(hub.machine(), 8123, bodies, close.token()));
    co_await loop.sleep_for(25_s);
    with_hub = std::exchange(shown, {});
    close.request_cancel();
    hub.switch_off(); // it says goodbye
    co_await loop.sleep_for(5_s);
    after = std::exchange(shown, {});
    over.request_cancel();
  }
  task<void> with_fridge(auto& net, fridge& inside) {
    io::cancel_source over;
    co_await exec::when_all(over, live_at_home(net, inside, over.token()), pass(net.loop(), over));
  }
};

} // namespace

TEST_CASE("fridge: at home it finds the hub by itself, and reports as long as that is there") {
  shown.clear();
  net::testing::office office;
  net::testing::office_board board(office);
  net::machine net(board, {.hostname = "fridge-3"});
  fridge inside(display);
  evening home{office};
  net::run(net, [&](auto& on) { return home.with_fridge(on, inside); });
  CHECK(home.before == std::vector<std::string>{"no hub in this house"});
  CHECK(home.with_hub == std::vector<std::string>{"The house", "The house", "The house"});
  CHECK(home.bodies == std::vector<std::string>{"4.0", "4.3", "4.6"});
  CHECK(home.after == std::vector<std::string>{"no hub in this house"});
  io::cancel_source none;
  office.finish(none);
}
