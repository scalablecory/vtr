// The test of printers.hpp, on a network that the test makes up: a printer on two links, two of one
// name, nobody, and no cable. Nothing leaves the program, and the two seconds pass at once.
#include "printers.hpp"

#include <vtr/neighbors/look_error.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using net_lab = vtr::net::testing::made_up_network;
using vtr::net::testing::made_up_link;
using vtr::net::testing::made_up_neighbor;

int main() {
  const auto say = [](auto& net) { return say_printers(net); };
  const vtr::net::testing::made_up_neighbor_config printer{
      .offers = {{"Office", "_ipp._tcp", 631, {"ty=Model 5"}}}};
  {
    std::println("by cable and by radio:");
    net_lab net;
    net.join(made_up_link::wireless);
    const made_up_neighbor by_cable(net, made_up_link::cable, "office", printer);
    const made_up_neighbor by_radio(net, made_up_link::wireless, "office", printer);
    vtr::net::run(net, say);
  }
  {
    std::println("two of one name:");
    net_lab net;
    const made_up_neighbor upstairs(net, made_up_link::cable, "upstairs", printer);
    const made_up_neighbor downstairs(net, made_up_link::cable, "downstairs", printer);
    vtr::net::run(net, say);
  }
  std::println("nobody:");
  net_lab net;
  vtr::net::run(net, say);

  net.leave(made_up_link::cable);
  vtr::net::testing::expect_failure(net, say, vtr::net::look_error::no_network);
}
