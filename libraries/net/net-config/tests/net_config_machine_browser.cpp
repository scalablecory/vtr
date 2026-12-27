// The programs of vtr/neighbors/find_services.hpp and service_browser.hpp on a net::machine: the
// same lines as on a system.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/neighbors/testing/names_contract.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/net_config/service_browser.hpp>

#include "machine_lab.hpp"

namespace {

constexpr mdns::service laser{.instance = "Laser", .type = "_ipp._tcp", .port = 631};
constexpr mdns::service raw{.instance = "Plotter", .type = "_pdl-datastream._tcp", .port = 9100};
using lines = std::vector<std::string>;

// The program that a system runs too. A computer without one gets its address first.
template <class Network>
task<void> list_printers(Network& net, net::look_options how, lines& out) {
  const auto found = co_await net::find_services(net, net::kind::printers, how);
  for (const net::service& one : found)
    out.push_back(std::string(one.name) + " at " + io::text(one.address).c_str());
}

task<void> beside_a_name(machine_type& net) {
  net::machine_name name(net, {.hostname = "coffee"});
  bool told = false;
  try {
    (void)co_await net::find_services(net, "_ipp._tcp");
  } catch (const state_conflict& e) {
    told = e.is(net::look_error::port_taken);
  }
  CHECK(told);
  // The name has the port, and lends it.
  net::testing::name_cases::at_work named(net.loop(), name);
  lines out;
  co_await list_printers(name, {.within = 5_s}, out);
  CHECK(out == lines{"Laser at 10.0.0.10:631"});
  co_await named.end();
}

// One of two printers loses its power, and the cable is out for two seconds. A machine with its own
// name lends the browser its port.
struct across {
  std::optional<io::ipv6_address> before, after; // the machine's
  std::uint64_t questions = 0;                   // in the twenty seconds after that
  lines told;
};
task<void> keep(net::service_browser& from, lines& out) {
  while (const auto news = co_await from.next())
    out.push_back(std::string(describe(news->what)) + " " + news->name);
}
task<across> cable_out(office_machine& in, auto& from, net::testing::neighbor& goes) {
  across all;
  net::service_browser printers(from, net::kind::printers);
  net::testing::name_cases::at_work looking(in.net.loop(), printers);
  in.net.loop().spawn(keep(printers, all.told));
  (void)co_await in.net.loop().sleep_for(1000_s); // the next question is minutes away
  all.before = in.net.own_address();
  const std::uint64_t asked = printers.stats().questions;
  goes.pull_plug();
  in.net.card().unplug();
  (void)co_await in.net.loop().sleep_for(2_s);
  in.net.card().plug_in();
  (void)co_await in.net.loop().sleep_for(20_s);
  all.after = in.net.own_address();
  all.questions = printers.stats().questions - asked;
  const lines now = all.told;
  co_await looking.end();
  all.told = now;
  co_return all;
}
task<across> named_cable_out(office_machine& in, net::testing::neighbor& goes) {
  net::machine_name name(in.net, {.hostname = "coffee"});
  net::testing::name_cases::at_work named(in.net.loop(), name);
  const across all = co_await cable_out(in, name, goes);
  co_await named.end();
  co_return all;
}

} // namespace

TEST_CASE(
    "machine: a cable that was out for a moment may lead to another network: its browser asks "
    "anew, and what is silent goes") {
  for (const bool named : {false, true}) {
    office_machine in;
    in.office.add_neighbor("printer", laser);
    net::testing::neighbor& goes = in.office.add_neighbor("plotter", raw);
    const across all = net::run(in.net, [&](auto& on) {
      return named ? named_cable_out(in, goes) : cable_out(in, on, goes);
    });
    CHECK(all.before.has_value());
    CHECK(all.after == all.before);
    CHECK(all.told == (lines{"found Laser", "found Plotter", "gone Plotter"}));
    CHECK(all.questions >= 3u);
  }
}

TEST_CASE("machine: a program lists the printers with the lines that it has on a system") {
  office_machine in;
  in.office.add_neighbor("printer", laser);
  in.office.add_neighbor("plotter", raw);
  lines out;
  net::run(in.net, [&](auto& on) { return list_printers(on, {}, out); });
  CHECK(out == lines{"Laser at 10.0.0.10:631", "Plotter at 10.0.0.11:9100"});
}

TEST_CASE("machine: a list without a cable says why there is none") {
  office_machine in;
  in.net.card().unplug();
  bool told = false;
  lines out;
  try {
    net::run(in.net, [&](auto& on) { return list_printers(on, {}, out); });
  } catch (const connection_failure& e) {
    told = e.is(net::look_error::no_network);
  }
  CHECK(told);
}

TEST_CASE("machine: a name has the port that a browser would take, and lends it") {
  office_machine in;
  in.office.add_neighbor("printer", laser);
  net::run(in.net, [](auto& on) { return beside_a_name(on); });
}
