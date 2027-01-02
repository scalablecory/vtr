// The receive contract's fixture over a fixture of two connected hosts (netstack_test.hpp's
// stream_fixture, ipv6_test.hpp's stream6_fixture), whose stream it gives as `Stream`.
#pragma once

#include <algorithm>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vtr/io/testing/receive_contract.hpp>
#include <vtr/net/testing/sim_network.hpp>

template <class Hosts, class Stream = typename Hosts::stream_type>
struct receive_fixture : Hosts {
  using Hosts::Hosts;
  using stream_type = Stream;
  // A lost segment is sent again, and a small window is probed, within it.
  static constexpr vtr::time::duration settles = vtr::time::seconds(3);

  vtr::task<std::pair<Stream, Stream>> connect() {
    auto [a, b] = co_await Hosts::connect();
    co_return std::pair{Stream(std::move(a)), Stream(std::move(b))};
  }
  vtr::task<void> pause(vtr::time::duration how_long) { co_await this->n.ex.sleep_for(how_long); }
  // The first window; a larger one comes only for a reader who consumes.
  std::size_t most_unread() const noexcept {
    return std::min<std::size_t>(this->n.tcp_largest_window, 65536);
  }
  std::size_t held() const noexcept {
    std::size_t buffers = 0;
    for (const auto& host : this->n.hosts)
      buffers += host->tcp.rx.in_use();
    return buffers;
  }
};

// Every case of the suite over fixtures that `make` gives.
template <class Make>
bool passes_receive_contract(Make make, bool resets_arrive = true) {
  bool all = true;
  for (const char* const name : vtr::io::testing::receive_case_names) {
    // Nothing acknowledges an RST: a lost one is never sent again.
    if (!resets_arrive && std::string_view(name).starts_with("reset_"))
      continue;
    auto fixture = make();
    const auto said = vtr::io::testing::run_receive_case(*fixture, name);
    if (!said.ok()) {
      std::printf("%s: %s (line %d) %s\n", name, said.expr, said.line, said.what);
      all = false;
    }
  }
  return all;
}
