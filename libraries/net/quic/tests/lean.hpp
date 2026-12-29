// A pair whose connections have their memory on demand, and what the tests of that
// (quic_on_demand_test, quic_short_of_rings_test) ask of a connection.
#pragma once

#include <array>
#include <cstddef>
#include <vector>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

namespace quic_test {

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

constexpr std::size_t ring = 8192;
using lean = pooled_connection_storage<16, ring, 4096, 64>;
using lean_harness = basic_harness<lean>;

struct lean_pair : established<lean> {
  using established<lean>::established;

  lean& server() { return h.ss.front(); }
  lean& client() { return h.cs.front(); }
  // Rings that the server, or the client, holds now.
  std::size_t server_rings() { return server().rings.stats().live_bytes / ring; }
  std::size_t client_rings() { return client().rings.stats().live_bytes / ring; }
  void quiet() { REQUIRE(h.settle(time::milliseconds(300))); }
  // The client goes deaf: packets forged in its name are acknowledged to it otherwise.
  void deafen_client() {
    h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  }
};

inline std::size_t opened(lean_pair& e) {
  std::size_t count = 0;
  for (const event& one : e.h.events(e.h.server))
    count += one.kind == event_kind::stream_opened;
  return count;
}

inline std::size_t read_all(connection& c, stream_id id) {
  std::array<std::byte, 2 * ring> into{};
  bool fin = false;
  const auto n = c.read(id, into, fin);
  return n ? *n : 0;
}

inline bool was_reset(connection& c, stream_id id) {
  std::array<std::byte, 8> into{};
  bool fin = false;
  const auto n = c.read(id, into, fin);
  return !n && n.error() == stream_error::reset;
}

inline std::vector<std::byte> join(std::vector<std::byte> first,
                                   const std::vector<std::byte>& second) {
  first.insert(first.end(), second.begin(), second.end());
  return first;
}

} // namespace quic_test
