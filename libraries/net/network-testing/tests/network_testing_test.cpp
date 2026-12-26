// A made_up_network: the contract of every network, its machines and what goes wrong with them,
// servers that play steps, and what it says of a program that is stuck.
#include <string>
#include <vtr/coro/when_all.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/net/testing/system_network_checks.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::expect_failure;
using net::testing::made_up_network;
using net::testing::server;
using net::testing::step;

namespace {

// Says "?\n" to a server and gives all that it answers, until it hangs up.
task<std::string> ask(auto& net, std::string_view host, io::cancel_token stop = {}) {
  auto names = net.resolver();
  auto stream = co_await net::connect(net, names, host, 7000);
  char question[] = "?\n";
  auto out = lease::borrow(std::as_writable_bytes(std::span(question, 2)));
  out.set_region(0, 2);
  (void)co_await stream.write(std::move(out), stop);
  std::string all;
  while (true) {
    std::string part(100, '\0');
    const auto got =
        co_await stream.read(lease::borrow(std::as_writable_bytes(std::span(part))), stop);
    if (!got.status || *got.status == 0)
      co_return all;
    all.append(part, 0, *got.status);
  }
}
constexpr auto ask_lab = [](auto& net) { return ask(net, "lab.example"); };

} // namespace

TEST_CASE("network-testing: the made-up network is one as a system's") {
  CHECK(net::testing::passes_suite<made_up_network>(net::testing::loopback6));
  CHECK(net::testing::passes_suite<made_up_network>(net::testing::loopback4));
}

TEST_CASE("network-testing: a server plays its steps to each connection") {
  made_up_network net;
  server lab(net, "lab.example", 7000,
             {step::hears("\n"), step::says("21."), step::waits(2_s), step::says("5\n"),
              step::hangs_up()});
  const auto before = net.loop().now();
  CHECK_EQ(net::run(net, ask_lab), "21.5\n");
  CHECK(net.loop().now() - before > 2_s);
  CHECK(net.loop().now() - before < 3_s);
  CHECK_EQ(net::run(net, ask_lab), "21.5\n");
  CHECK_EQ(lab.connections(), 2u);
  CHECK_EQ(lab.heard(), "?\n");
}

TEST_CASE("network-testing: a program that waits for what never comes is told so") {
  const auto [panicked, text] = testing::panics_with([] {
    made_up_network net;
    server lab(net, "lab.example", 7000, {step::hears("!")});
    (void)net::run(net, ask_lab);
  });
  CHECK(panicked);
  CHECK(
      text.contains("the program waits for something that never comes: lab.example:7000 has a "
                    "connection, heard 2 bytes, and waits for \"!\". Give the call a time limit"));
}
