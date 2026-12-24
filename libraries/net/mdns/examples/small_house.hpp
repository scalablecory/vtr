// A network that exists only in the program, for the examples and for your tests: a machine
// with an address, and a laptop that looks for it. Its time is a number, so an hour takes none.
#pragma once

#include "finder.hpp"

#include <cstdio>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>

struct small_house {
  vtr::net::testing::sim_network net;
  vtr::net::stack& machine = net.add_host(2).net; // 10.0.0.2
  vtr::exec::executor& loop = net.ex;
  finder laptop{net.add_host(9).net, loop};

  // Runs `program` to its end; false when it is not over after a day of the network's time.
  [[nodiscard]] bool run(vtr::task<void> program) {
    return net.run(std::move(program), vtr::time::seconds(86'400));
  }
  // The time since the house was built.
  [[nodiscard]] double seconds() { return static_cast<double>(loop.now().ns) * 1e-9; }

  // What somebody sees who types this name into the laptop's browser.
  vtr::task<void> type_in(const char* host) {
    const auto address = co_await laptop.find_host(host, {});
    char text[16] = {};
    if (address)
      vtr::io::format(*address, text);
    std::printf("%6.1f s: %s is %s\n", seconds(), host, address ? text : "not found");
  }
  // What the laptop lists.
  vtr::task<void> list(const char* type) {
    const auto all = co_await laptop.find_services(type, {});
    if (all.empty())
      std::printf("%6.1f s: nobody offers %s\n", seconds(), type);
    for (const found_service& s : all) {
      char text[16] = {};
      vtr::io::format(s.address, text);
      std::printf("%6.1f s: \"%s\" on %s, %s:%u\n", seconds(), s.name.c_str(), s.host.c_str(), text,
                  s.port);
    }
  }
};
