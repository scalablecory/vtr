// The test of printers.hpp, on a network that the test makes up: a printer on two links, two of one
// name, nobody, and no cable. Nothing leaves the program, and the two seconds pass at once.
#include "printers.hpp"

#include <cstdlib>
#include <print>
#include <vtr/neighbors/look_error.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using net_lab = vtr::net::testing::made_up_network;
using vtr::net::testing::made_up_link;
using vtr::net::testing::made_up_neighbor;

// Ends the test with 1 when the program finds something else.
void expect(const char* where, net_lab& lab, std::string_view expected) {
  const auto list = vtr::net::run(lab, [](auto& net) { return list_printers(net); });
  std::print("{}:\n{}", where, list);
  if (list == expected)
    return;
  std::print("and not as it should be:\n{}", expected);
  std::exit(1);
}

int main() {
  const vtr::net::testing::made_up_neighbor_config printer{
      .offers = {{"Office", "_ipp._tcp", 631, {"ty=Model 5"}}}};
  {
    net_lab net;
    net.join(made_up_link::wireless);
    const made_up_neighbor by_cable(net, made_up_link::cable, "office", printer);
    const made_up_neighbor by_radio(net, made_up_link::wireless, "office", printer);
    expect("by cable and by radio", net, "Office, a Model 5, at 192.0.2.11:631\n");
  }
  {
    net_lab net;
    const made_up_neighbor upstairs(net, made_up_link::cable, "upstairs", printer);
    const made_up_neighbor downstairs(net, made_up_link::cable, "downstairs", printer);
    expect("two of one name", net,
           "Office, a Model 5, at 192.0.2.11:631\n"
           "Office (2), a Model 5, at 192.0.2.12:631\n"); // the second renames itself
  }
  net_lab net;
  expect("nobody", net, "no printer answered\n");

  net.leave(made_up_link::cable);
  vtr::net::testing::expect_failure(
      net, [](auto& lab) { return list_printers(lab); }, vtr::net::look_error::no_network);
}
