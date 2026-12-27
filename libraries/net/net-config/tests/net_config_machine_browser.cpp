// The programs of vtr/neighbors/find_services.hpp and service_browser.hpp on a net::machine: the
// same lines as on a system.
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

} // namespace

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
