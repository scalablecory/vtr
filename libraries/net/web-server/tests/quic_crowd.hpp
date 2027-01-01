// Many clients over HTTP/3 in one program, each with little memory of its own: some 10,000 that
// stay, and those that send one datagram and are never heard of again, as a forged one would.
#pragma once

#include "http3_caller.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/connection_memory.hpp>

namespace lamp_house {

// What the clients share.
class quic_crowd {
public:
  // `certificate` is the server's.
  explicit quic_crowd(std::vector<std::byte> certificate) : auth{std::move(certificate)} {}
  quic_crowd(const quic_crowd&) = delete;
  quic_crowd& operator=(const quic_crowd&) = delete;

  random::seeded_source entropy{77};
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  quic_caller::no_clock clock;
  quic_caller::knows auth;
  paged_buffer_pool<> datagrams{2048}, rings{16384};
  paged_buffer_pool<> handshakes{static_cast<std::uint32_t>(quic::handshake_memory(8192))};
  quic::connection_pools pools{rings, handshakes};
};

// One of them. It asks for /porch, stays without a word and asks again when it is told to.
template <class Socket = io::legacy_datagram_socket<made_up_network::socket_type>>
class quic_guest_over {
  using session = quic::tls_client_session<tls::default_provider, quic_caller::knows>;

public:
  explicit quic_guest_over(quic_crowd& in) : in_(&in), conn_(room_.memory(in.pools)) {
    app.close_when_done = false;
  }
  quic_guest_over(const quic_guest_over&) = delete;
  quic_guest_over& operator=(const quic_guest_over&) = delete;

  void ask(std::string_view path = "/porch") {
    http3::testing::exchange one;
    one.path = path;
    one.authority = "localhost";
    app.requests.push_back(std::move(one));
    if (driver_ != nullptr)
      driver_->wake();
  }
  // Its first datagram, into `out`; the size.
  std::size_t begin(std::span<std::byte> out, time::instant now, io::ipv6_endpoint to) {
    static constexpr std::string_view versions[] = {"h3"};
    with_.emplace(typename session::config{.random = in_->drbg,
                                           .clock = tls::clock_ref(in_->clock),
                                           .authenticator = in_->auth,
                                           .server_name = "localhost",
                                           .alpn = versions});
    tls_ = std::make_unique<session>(*with_);
    VTR_ASSERT(in_->entropy.fill(key_));
    quic::config config{.entropy = random::entropy_ref(in_->entropy), .static_key = key_};
    config.local_cid_length = 8;
    config.idle_timeout = time::hours(2);
    VTR_ASSERT(conn_.connect(config, *tls_, quic::to_path(to), now));
    return out.empty() ? 0 : conn_.send(out, now).size;
  }
  // Until the connection has ended, or `stop`.
  task<void> run(made_up_network& net, std::uint16_t port, io::cancel_token stop) {
    Socket socket(net.bind({here, 0}));
    co_await run_at(socket, net.loop(), {here, port}, stop);
  }
  // The same from a socket of some network.
  task<void> run_at(Socket& socket, exec::executor& loop, io::ipv6_endpoint to,
                    io::cancel_token stop) {
    quic::driver_stats stats;
    quic::driver<Socket, exec::executor> driver(socket, loop, in_->datagrams, stats);
    (void)begin({}, loop.now(), to);
    driver_ = &driver;
    co_await driver.run(conn_, app, stop);
    driver_ = nullptr;
  }
  [[nodiscard]] std::size_t answered() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(app.requests, [](const auto& one) { return one.status == 200; }));
  }

  // After `begin`, without a driver.
  [[nodiscard]] quic::connection& connection() { return conn_; }

  http3::testing::client app;

private:
  quic_crowd* in_;
  quic::lean_connection_storage<16, 16> room_;
  std::optional<typename session::config> with_;
  std::unique_ptr<session> tls_;
  std::array<std::byte, 32> key_{}; // read as long as the connection lives
  quic::connection conn_;
  quic::driver<Socket, exec::executor>* driver_ = nullptr; // while `run` goes on
};
using quic_guest = quic_guest_over<>;

// A client that has all of the server's first answer, and whose own answer is lost: for it the
// handshake is done, and the server has no proof of its address.
class half_open_guest {
public:
  half_open_guest(made_up_network& net, quic_crowd& in)
      : net_(&net), in_(&in), one_(in), socket_(net.bind({here, 0})) {}
  half_open_guest(const half_open_guest&) = delete;
  half_open_guest& operator=(const half_open_guest&) = delete;

  task<void> knock() {
    lease out = in_->datagrams.try_acquire();
    out.commit(static_cast<std::uint32_t>(one_.begin(out.spare(), net_->loop().now(), server)));
    (void)co_await socket_.send_to(std::move(out), server);
    co_await hear();
  }
  // Takes what has come.
  task<void> hear() {
    while (true) {
      auto got = co_await io::within(net_->loop(), time::milliseconds(2), [&](auto stop) {
        return socket_.receive_from(in_->datagrams.try_acquire(), stop);
      });
      if (!got.status)
        co_return;
      quic::connection& conn = one_.connection();
      conn.receive(got.buffer.bytes(), quic::to_path(server), 0, net_->loop().now());
      std::array<std::byte, 1500> lost;
      while (conn.send(lost, net_->loop().now()).size != 0) {
      }
    }
  }
  [[nodiscard]] bool thinks_it_is_in() {
    return one_.connection().state() == quic::conn_state::established;
  }
  // Whether the server said that it has no room.
  [[nodiscard]] bool was_told() {
    return one_.connection().state() == quic::conn_state::draining &&
           one_.connection().close_reason().code ==
               static_cast<std::uint64_t>(quic::transport_error::connection_refused);
  }

private:
  const io::ipv6_endpoint server{here, 8080};
  made_up_network* net_;
  quic_crowd* in_;
  quic_guest one_;
  io::legacy_datagram_socket<made_up_network::socket_type> socket_;
};

// What a stranger sends in somebody else's name: a first datagram, one that also ends its
// connection, or first the one and then the other.
enum class forged : std::uint8_t { opens, closes, opens_and_closes };

// `count` clients that send that from an address of their own, and nothing more. How many were
// asked to prove their address first.
inline task<std::size_t> send_forged(made_up_network& net, quic_crowd& in, std::size_t count,
                                     forged what = forged::opens) {
  std::size_t asked = 0;
  for (std::size_t i = 0; i < count; ++i) {
    quic_guest one(in);
    io::legacy_datagram_socket<made_up_network::socket_type> socket(net.bind({here, 0}));
    const io::ipv6_endpoint to(here, 8080);
    lease out = in.datagrams.try_acquire();
    const auto closes = [&] {
      one.connection().close(0);
      return one.connection().send(out.spare(), net.loop().now()).size;
    };
    std::size_t size = one.begin(what == forged::closes ? std::span<std::byte>() : out.spare(),
                                 net.loop().now(), to);
    if (what == forged::closes)
      size = closes();
    out.commit(static_cast<std::uint32_t>(size));
    (void)co_await socket.send_to(std::move(out), to);
    if (what == forged::opens_and_closes) {
      out = in.datagrams.try_acquire();
      size = closes();
      out.commit(static_cast<std::uint32_t>(size));
      (void)co_await socket.send_to(std::move(out), to);
    }
    const auto got = co_await io::within(net.loop(), time::milliseconds(1), [&](auto stop) {
      return socket.receive_from(in.datagrams.try_acquire(), stop);
    });
    // RFC 9000 17.2.5: a long header of type 3.
    asked += got.status && !got.buffer.bytes().empty() &&
                     (std::to_integer<unsigned>(got.buffer.bytes()[0]) & 0xf0U) == 0xf0U
                 ? 1
                 : 0;
  }
  co_return asked;
}

} // namespace lamp_house
