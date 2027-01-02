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
    std::size_t bytes = 0;
    for (const auto& host : this->n.hosts)
      bytes += host->tcp.rx.in_use() * host->tcp.rx.buffer_size();
    return bytes;
  }
};

// The stack of the reader's host ends the connection itself (`end`) while the reader holds a
// piece of 3,000 bytes and nobody waits. The piece stays and is used up; then comes the end, when
// the peer's had come before (`with_end`), else the failure. `converted`: read by the contract,
// else with read().
template <class F, class End>
vtr::task<void> ended_by_the_stack(F& fixture, End end, bool with_end, bool converted,
                                   vtr::io::testing::report& rep) {
  namespace cases = vtr::io::testing::receive_cases;
  using vtr::io::arrival;
  auto [a, b] = co_await fixture.connect();
  co_await cases::sends(fixture, a, 0, 3000);
  if (with_end)
    a.shutdown_write();
  co_await fixture.pause(F::settles);
  (void)co_await b.wait(2999);
  const auto piece = b.data();
  VTR_CONTRACT(rep, piece.size() == 3000);
  end();
  co_await fixture.pause(vtr::time::milliseconds(10));
  VTR_CONTRACT(rep, b.data().data() == piece.data() && b.data().size() == 3000);
  VTR_CONTRACT(rep, cases::is_sent(piece, 0));
  if (converted) {
    b.consume(2000); // enough for a segment that says so
    co_await fixture.pause(vtr::time::milliseconds(10));
    VTR_CONTRACT(rep, b.data().size() == 1000 && cases::is_sent(b.data(), 2000));
    const arrival rest = co_await b.wait(999);
    VTR_CONTRACT(rep, rest == arrival::data);
  } else {
    for (std::size_t at = 0; at < 3000;) {
      const auto got = co_await b.read(fixture.buffer());
      VTR_CONTRACT(rep, got.status && *got.status != 0);
      VTR_CONTRACT(rep, cases::is_sent(got.buffer.bytes(), at));
      at += *got.status;
    }
  }
  const std::size_t left = b.data().size();
  if (with_end) {
    const arrival said = co_await b.wait(left);
    VTR_CONTRACT(rep, said == arrival::ended);
  } else {
    VTR_CONTRACT_THROWS(rep, co_await b.wait(left), vtr::connection_failure,
                        vtr::io::error::connection_aborted);
  }
  VTR_CONTRACT(rep, b.data().size() == left);
  b.close();
  VTR_CONTRACT(rep, fixture.held() == 0);
  a.abort();
}
// The four ways through it, each over a fixture of its own. `end`: of a fixture.
template <class Make, class End>
bool stack_end_loses_nothing(Make make, End end) {
  bool all = true;
  for (const bool with_end : {false, true}) {
    for (const bool converted : {false, true}) {
      auto fixture = make();
      vtr::io::testing::report rep;
      const bool ran = fixture->run(
          ended_by_the_stack(*fixture, [&] { end(*fixture); }, with_end, converted, rep));
      if (!ran || !rep.ok()) {
        std::printf("end %d, converted %d: %s (line %d)\n", with_end, converted,
                    rep.expr != nullptr ? rep.expr : "did not end", rep.line);
        all = false;
      }
    }
  }
  return all;
}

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
