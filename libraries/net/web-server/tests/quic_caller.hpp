// A client that speaks HTTP/3 over any network of vtr/net/network.hpp, to a server on this machine
// whose certificate it knows.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/x509/certificate.hpp>

namespace quic_caller {

using namespace vtr;

// Accepts a server that has this certificate alone; when it is empty, any.
struct knows {
  static constexpr std::size_t max_chain = 2;
  std::vector<std::byte> certificate;
  tls::result<x509::public_key_view> authenticate(tls::certificate_chain chain, std::string_view,
                                                  std::int64_t) noexcept {
    if (chain.empty() || (!certificate.empty() && !std::ranges::equal(chain[0], certificate)))
      return std::unexpected(tls::alert::bad_certificate);
    const auto leaf = x509::parse(chain[0]);
    if (!leaf)
      return std::unexpected(tls::alert::bad_certificate);
    return leaf->key;
  }
};
struct no_clock {
  [[nodiscard]] std::int64_t unix_ms() const noexcept { return 0; }
};

// One connection. Its requests are in `app`, which a test may add to while `run` goes on.
template <class Network>
class line_to {
  using session = quic::tls_client_session<tls::default_provider, knows>;
  using socket_type = io::legacy_datagram_socket<typename Network::socket_type>;

public:
  line_to(Network& net, std::vector<std::byte> certificate)
      : net_(&net), entropy_(++callers), auth_{std::move(certificate)} {}
  line_to(const line_to&) = delete;
  line_to& operator=(const line_to&) = delete;

  // Until the connection has ended, or `stop`.
  task<void> run(std::uint16_t port, io::cancel_token stop = {}) {
    const auto here = io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));
    socket_type socket(net_->bind({here, 0}));
    std::array<std::byte, 32> key{};
    VTR_ASSERT(entropy_.fill(key));
    static constexpr std::string_view versions[] = {"h3"};
    const typename session::config with{.random = drbg_,
                                        .clock = tls::clock_ref(clock_),
                                        .authenticator = auth_,
                                        .server_name = "localhost",
                                        .alpn = versions};
    session tls(with);
    quic::connection conn(pools_.memory());
    quic::config config{.entropy = random::entropy_ref(entropy_), .static_key = key};
    config.local_cid_length = 8;
    config.idle_timeout = idle;
    config.max_udp_payload_size = datagrams_.buffer_size(); // as a browser tells what it takes
    quic::driver<socket_type, exec::executor> driver(socket, net_->loop(), datagrams_, stats);
    const auto wakes = [&] { driver.wake(); };
    wake_ = wakes;
    if (conn.connect(config, tls, quic::to_path(io::ipv6_endpoint(here, port)), net_->loop().now()))
      co_await driver.run(conn, app, stop);
    wake_ = nullptr;
    connected = conn.handshake_confirmed() || app.closed();
  }
  // Has `app` look at its requests again, for one that was added or may send on.
  void wake() const {
    if (wake_)
      wake_();
  }

  http3::testing::client app;
  time::duration idle = time::minutes(5); // the timeout that it names; none: {}
  bool connected = false;
  quic::driver_stats stats;

private:
  static inline std::uint64_t callers = 0; // each has connection IDs of its own
  paged_buffer_pool<> rings_{65536},
      handshakes_{static_cast<std::uint32_t>(quic::handshake_memory(8192))};
  quic::connection_pools pools_{rings_, handshakes_};
  Network* net_;
  std::function<void()> wake_; // the driver's, while `run` goes on
  random::seeded_source entropy_;
  crypto::hmac_drbg drbg_ =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy_)});
  no_clock clock_;
  knows auth_;
  fixed_buffer_pool<2048, 64> datagrams_;
};

} // namespace quic_caller
