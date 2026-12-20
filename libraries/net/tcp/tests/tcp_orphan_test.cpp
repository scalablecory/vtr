// Application CLOSE loses the read side; shutdown_write alone remains a half-close.
// The existing TCP harness encodes, checksums and delivers reset output on its wire.
#include "tcp_test.hpp"

namespace {
constexpr std::byte byte{0x51};

// A valid peer segment, with offsets relative to the established receive sequence.
tcp::segment peer_data(harness& wire, unsigned offset = 0) {
  tcp::segment incoming = wire.last[1];
  incoming.flags = tcp::flag::ack;
  incoming.sequence = tcp::seq{5001u + offset};
  incoming.acknowledgment = tcp::seq{1001};
  incoming.payload = {&byte, 1};
  return incoming;
}

void expect_reset(harness& wire) {
  CHECK(wire.c[0].finished());
  REQUIRE(wire.c[0].error().has_value());
  CHECK(*wire.c[0].error() == io::error::connection_aborted);
  wire.flush(0);
  REQUIRE(!wire.sent[0].empty());
  CHECK(wire.sent[0].back().seg.has(tcp::flag::rst));
  REQUIRE(wire.run_until([&] { return wire.c[1].finished(); }));
  REQUIRE(wire.c[1].error().has_value());
  CHECK(*wire.c[1].error() == io::error::connection_reset);
}
} // namespace

TEST_CASE("tcp orphan: accepted late in-order and out-of-order payload sends a reset") {
  for (unsigned offset : {0u, 8u}) {
    harness wire;
    wire.connect();
    wire.c[0].shutdown_write();
    wire.c[0].orphan(wire.now);
    wire.c[0].on_segment(peer_data(wire, offset), wire.now);
    expect_reset(wire);
  }
}

TEST_CASE("tcp orphan: pending in-order and out-of-order data sends a reset at close") {
  for (unsigned offset : {0u, 8u}) {
    harness wire;
    wire.connect();
    wire.c[0].on_segment(peer_data(wire, offset), wire.now);
    CHECK_EQ(wire.c[0].readable_bytes(), offset == 0 ? 1u : 0u);
    if (offset != 0)
      CHECK_EQ(wire.c[0].stats().out_of_order, 1u);
    wire.c[0].shutdown_write();
    wire.c[0].orphan(wire.now);
    expect_reset(wire);
  }
}

TEST_CASE("tcp orphan: ordinary half-close still delivers data in the open direction") {
  harness wire;
  wire.connect();
  wire.c[0].shutdown_write();
  CHECK_EQ(wire.c[1].write({&byte, 1}), 1u);
  wire.c[1].push();
  REQUIRE(wire.run_until([&] { return wire.c[0].readable_bytes() == 1 && wire.c[1].eof(); }));
  CHECK(!wire.c[0].error().has_value());
  std::byte received{};
  CHECK_EQ(wire.c[0].read({&received, 1}), 1u);
  CHECK(received == byte);
}

TEST_CASE("tcp orphan: duplicate and out-of-window payload do not report new data loss") {
  harness wire;
  wire.connect();
  wire.c[0].on_segment(peer_data(wire), wire.now);
  std::byte received{};
  REQUIRE(wire.c[0].read({&received, 1}) == 1);
  wire.c[0].shutdown_write();
  wire.c[0].orphan(wire.now);
  wire.c[0].on_segment(peer_data(wire), wire.now);       // entirely old duplicate
  wire.c[0].on_segment(peer_data(wire, 8193), wire.now); // beyond the receive window
  CHECK(!wire.c[0].error().has_value());
  CHECK(!wire.c[0].finished());
  wire.c[0].on_segment(peer_data(wire, 1), wire.now); // accepted new byte
  expect_reset(wire);
}

TEST_CASE("tcp orphan: ACK and peer FIN alone retain orderly close") {
  harness wire;
  wire.connect();
  wire.c[0].shutdown_write();
  wire.c[0].orphan(wire.now);
  auto incoming = peer_data(wire);
  incoming.payload = {};
  wire.c[0].on_segment(incoming, wire.now);
  CHECK(!wire.c[0].error().has_value());
  incoming.flags |= tcp::flag::fin;
  wire.c[0].on_segment(incoming, wire.now);
  CHECK(wire.c[0].eof());
  CHECK(!wire.c[0].error().has_value());
  wire.flush(0);
  for (const auto& output : wire.sent[0])
    CHECK(!output.seg.has(tcp::flag::rst));
}
