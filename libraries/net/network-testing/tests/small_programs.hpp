// Programs of a few lines for the tests of the made-up network, each as somebody writes it.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::expect_failure;
using net::testing::made_up_config;
using net::testing::made_up_network;
using net::testing::server;
using net::testing::step;

// A lease over a text with static storage, to be sent.
inline lease text_lease(std::string_view text) {
  static std::vector<std::string> kept; // for the leases, until the program ends
  kept.emplace_back(text);
  auto out = lease::borrow(std::as_writable_bytes(std::span(kept.back())));
  out.set_region(0, static_cast<std::uint32_t>(text.size()));
  return out;
}

// Reads `stream` to its end, or until it is stopped.
inline task<std::string> read_all(auto& stream, io::cancel_token stop = {}) {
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

// Says "?\n" to a server and gives all that it answers, until it hangs up.
task<std::string> ask(auto& net, std::string_view host, io::cancel_token stop = {}) {
  auto names = net.resolver();
  auto stream = co_await net::connect(net, names, host, 7000);
  std::string question = "?\n";
  auto out = lease::borrow(std::as_writable_bytes(std::span(question)));
  out.set_region(0, 2);
  (void)co_await stream.write(std::move(out), stop);
  const std::string answer = co_await read_all(stream, stop);
  co_return answer;
}
inline constexpr auto ask_lab = [](auto& net) { return ask(net, "lab.example"); };
// The same, with a limit of its own.
task<std::string> ask_for(auto& net, time::duration most) {
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + most);
  const std::string answer = co_await ask(net, "lab.example", late.token());
  co_return late.requested() ? answer + " (late)" : answer;
}

// How many bytes each read of lab.example's answer gave.
task<std::vector<std::size_t>> reads(auto& net) {
  auto names = net.resolver();
  auto stream = co_await net::connect(net, names, "lab.example", 7000);
  std::vector<std::size_t> sizes;
  std::vector<std::byte> room(4096);
  while (true) {
    const auto got = co_await stream.read(lease::borrow(room));
    if (!got.status || *got.status == 0)
      co_return sizes;
    sizes.push_back(*got.status);
  }
}

task<void> rest(auto& net, time::duration time) { co_await net.loop().sleep_for(time); }
