// Which computers take connections at a port: all are asked at the same time. The program is
// whos_there.cpp, its test net_app_test.cpp.
#pragma once

#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: knock
// What `host` does when somebody comes to `port`, given a second.
task<void> knock(auto& net, auto& names, std::string_view host, std::uint16_t port,
                 std::string& found) {
  try {
    const auto made = co_await io::within(net.loop(), 1_s, [&](io::cancel_token stop) {
      return net::connect(net, names, host, port, stop);
    });
    found = made ? "is there" : "says nothing";
  } catch (const connection_failure& e) { // no such name, or nobody answers
    found = e.what();
  }
}

task<std::vector<std::string>> knock_everywhere(auto& net, auto& names,
                                                std::span<const std::string_view> hosts,
                                                std::uint16_t port) {
  std::vector<std::string> found(hosts.size());
  co_await exec::with_scope([&](exec::open_scope& all) {
    for (std::size_t i = 0; i < hosts.size(); ++i)
      all.start(knock(net, names, hosts[i], port, found[i]));
  });
  co_return found;
}

task<void> tell(auto& net, std::span<const std::string_view> hosts) {
  auto names = net.resolver(); // as this system finds them
  const auto found = co_await knock_everywhere(net, names, hosts, 80);
  for (std::size_t i = 0; i < hosts.size(); ++i)
    std::printf("%s: %s\n", hosts[i].data(), found[i].c_str());
}
// guide: end
