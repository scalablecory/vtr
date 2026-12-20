// Native TCP CLOSE and shutdown_write over the existing simulated Ethernet provider.
// A deadline bounds the negative control while every pending lease reaches completion.
#include "ipv4_test.hpp"

namespace {
task<void> close_then_data(sim_network& network, buffer_pool& buffers, bool half_close,
                           bool& reset_seen, bool& delivered) {
  auto listener = network.hosts[1]->net.tcp_listen(9000);
  net::tcp_stream client, server;
  co_await when_all(accept_into(listener, &server),
                    connect_into(network.hosts[0]->net, {addr(2), 9000}, &client));
  VTR_ASSERT(client.valid() && server.valid());
  if (half_close)
    server.shutdown_write();
  else
    server.close();
  auto eof = co_await client.read(buffers.try_acquire());
  CHECK(eof.status.has_value());
  if (eof.status)
    CHECK_EQ(*eof.status, 0u);
  eof.buffer.reset();
  constexpr std::string_view message = "late payload";
  auto bytes = buffers.try_acquire();
  std::memcpy(bytes.append(message.size()).data(), message.data(), message.size());
  auto written = co_await client.write(std::move(bytes), {}, io::write_option::flush);
  CHECK(written.status.has_value());
  written.buffer.reset();
  io::cancel_source timeout;
  exec::executor::deadline bound(network.ex, timeout, network.ex.now() + seconds(1));
  if (half_close) {
    auto read = co_await server.read(buffers.try_acquire(), timeout.token());
    delivered = read.status && *read.status == message.size() &&
                std::memcmp(read.buffer.bytes().data(), message.data(), message.size()) == 0;
    server.close();
  } else {
    bool reset_arrived = false;
    for (unsigned step = 0; step < 1000; ++step) {
      const auto* connection = network.hosts[0]->net.connection_for(client);
      reset_arrived = connection && connection->error() == io::error::connection_reset;
      if (reset_arrived)
        break;
      (void)co_await network.ex.sleep_for(milliseconds(1));
    }
    if (reset_arrived) {
      auto probe = buffers.try_acquire();
      probe.append(1)[0] = std::byte{0x51};
      try {
        (void)co_await client.write(std::move(probe), timeout.token(), io::write_option::flush);
      } catch (const connection_failure& failure) {
        reset_seen = failure.code() == io::error::connection_reset;
      }
    }
  }
  client.close();
}
} // namespace

TEST_CASE("netstack orphan: late data after application close reports a reset to the peer") {
  fixed_buffer_pool<2048, 8> buffers;
  sim_network network;
  network.add_host(1);
  network.add_host(2);
  bool reset_seen = false, delivered = false;
  REQUIRE(network.run(close_then_data(network, buffers, false, reset_seen, delivered), seconds(2)));
  CHECK_EQ(buffers.available(), 8u);
  CHECK(reset_seen);
  CHECK(!delivered);
  CHECK_EQ(network.hosts[0]->net.stats().tcp_reset_by_peer, 1u);
  CHECK_EQ(network.hosts[1]->net.stats().tcp_aborted, 1u);
}

TEST_CASE("netstack orphan: shutdown write retains application reads without reset") {
  fixed_buffer_pool<2048, 8> buffers;
  sim_network network;
  network.add_host(1);
  network.add_host(2);
  bool reset_seen = false, delivered = false;
  REQUIRE(network.run(close_then_data(network, buffers, true, reset_seen, delivered), seconds(2)));
  CHECK_EQ(buffers.available(), 8u);
  CHECK(delivered);
  CHECK(!reset_seen);
  CHECK_EQ(network.hosts[0]->net.stats().tcp_reset_by_peer, 0u);
  CHECK_EQ(network.hosts[1]->net.stats().tcp_aborted, 0u);
}
