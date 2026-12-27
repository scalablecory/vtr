// From a service that was found to a connection and to a web page there, on the made-up network.
#include <vtr/neighbors/find_services.hpp>

#include <array>
#include <cstddef>
#include <string_view>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using net::testing::made_up_link;
using net::testing::made_up_network;
using net::testing::step;

namespace {

task<void> reads_a_line(made_up_network& net) {
  const auto printers = co_await net::find_services(net, net::kind::printers);
  REQUIRE(printers.size() == 1u);
  auto line = co_await net.connect(printers.front().address, {});
  REQUIRE(line.has_value());
  std::array<std::byte, 16> room;
  const auto got = co_await line->read(lease::borrow(room), {});
  REQUIRE(got.status.has_value());
  CHECK(std::string_view(reinterpret_cast<const char*>(room.data()), *got.status) == "ready");
}

task<void> reads_a_page(made_up_network& net) {
  const auto machines = co_await net::find_services(net, "_http._tcp");
  REQUIRE(machines.size() == 1u);
  web::client web(net);
  auto page = co_await web.get(machines.front().url("/status"));
  CHECK_EQ(page.status(), 200);
  const std::string_view text = co_await page.text();
  CHECK(text == "two cups left");
}

} // namespace

TEST_CASE("services: a program connects to the address of the printer that it found") {
  made_up_network net;
  net::testing::made_up_neighbor printer(net, made_up_link::cable, "hall",
                                         {.offers = {{"Kitchen printer", "_ipp._tcp", 631}}});
  net::testing::server port(net, io::text(printer.address()).c_str(), 631, {step::says("ready")});
  net::run(net, [](auto& on) { return reads_a_line(on); });
  CHECK_EQ(port.connections(), 1u);
}

TEST_CASE("services: a web client reads the page of the coffee machine that was found") {
  made_up_network net;
  net::testing::made_up_neighbor coffee(net, made_up_link::cable, "coffee",
                                        {.offers = {{"Coffee machine", "_http._tcp", 8080}}});
  web::testing::server pages(net, "http://192.0.2.11:8080");
  pages.answer("/status", "two cups left");
  CHECK(coffee.address() == io::ipv4_address::from_octets(192, 0, 2, 11));
  net::run(net, [](auto& on) { return reads_a_page(on); });
  CHECK_EQ(pages.requests("/status"), 1u);
}
