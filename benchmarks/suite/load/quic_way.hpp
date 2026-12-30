// Connections by QUIC for the worker: each has a UDP socket of its own, as those of so many clients
// would, and TLS 1.3 with the cipher, the key exchange and the trust of every other secure
// connection here (secure.hpp).
//
// A `quic_way` moves datagrams as a stream moves bytes. What is in them is the connection's
// (quic::connection), which http3.hpp drives. One that nobody drives any more says goodbye:
// otherwise its server would keep it until its idle time is over.
//
// A connection takes about 95 KB, and 64 KB of addresses for each stream it may have, of which the
// system gives what the answers fill.
#pragma once

#include <algorithm>
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http3/frame.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect.hpp>

#include "secure.hpp"
#include "system.hpp"
#ifdef _WIN32
#include <concepts>
#include <vtr/net/system_network.hpp>

#include "machine_windows.hpp"
#endif

namespace load {

// The largest datagram that a server may send: what an Ethernet carries. Each connection has one
// such buffer to read into.
inline constexpr std::size_t datagram_room = 1500;

// A connection as http3.hpp drives it.
struct quic_end {
  vtr::quic::connection* connection;
  vtr::exec::executor* loop;
  vtr::quic::path_address from; // whence the last datagram came
  std::size_t requests_held; // that the connection has places for, with those that have ended and
                             // that the server has not yet said it has
};

// How many went to the server and came from it.
struct datagrams {
  std::uint32_t sent = 0;
  std::uint32_t came = 0;
};

// The server's name for why it ends a connection (RFC 9000 20.1), a static string. Empty for 0,
// which is no error.
[[nodiscard]] constexpr const char* name_of_quic(std::uint64_t code) noexcept {
  constexpr std::array<const char*, 17> names = {"",
                                                 "INTERNAL_ERROR",
                                                 "CONNECTION_REFUSED",
                                                 "FLOW_CONTROL_ERROR",
                                                 "STREAM_LIMIT_ERROR",
                                                 "STREAM_STATE_ERROR",
                                                 "FINAL_SIZE_ERROR",
                                                 "FRAME_ENCODING_ERROR",
                                                 "TRANSPORT_PARAMETER_ERROR",
                                                 "CONNECTION_ID_LIMIT_ERROR",
                                                 "PROTOCOL_VIOLATION",
                                                 "INVALID_TOKEN",
                                                 "APPLICATION_ERROR",
                                                 "CRYPTO_BUFFER_EXCEEDED",
                                                 "KEY_UPDATE_ERROR",
                                                 "AEAD_LIMIT_REACHED",
                                                 "NO_VIABLE_PATH"};
  if (code < names.size())
    return names[code];
  return code >= 0x100 && code <= 0x1ff ? "CRYPTO_ERROR" : "an error without a name";
}

// A server's refusal of a new connection by one of these codes, as a failure's detail.
enum class quic_refusal : std::uint16_t {};
inline constexpr vtr::error_domain quic_refusals{
    "quic", [](std::uint16_t code) noexcept { return name_of_quic(code); }};
constexpr const vtr::error_domain& domain_of(quic_refusal) noexcept { return quic_refusals; }
constexpr vtr::errc to_errc(quic_refusal) noexcept { return vtr::errc::connection_refused; }

namespace detail {

// What a connection stores, for so many streams at once and requests of so many bytes.
class quic_memory {
public:
  static constexpr std::size_t servers_streams = 8; // its own three, and room for others

  quic_memory(std::size_t at_once, std::size_t request)
      : streams_(places(at_once)), send_ring_(std::max<std::size_t>(request, 256)),
        sent_(std::clamp<std::size_t>(2 * at_once + 16, 32, 256)),
        room_(std::make_unique_for_overwrite<std::byte[]>(
            streams_.size() * (send_ring_ + receive_ring) + handshake_room)) {}

  [[nodiscard]] vtr::quic::connection_memory layout() noexcept {
    std::byte* at = room_.get();
    const auto take = [&at](std::size_t size) {
      return std::span(std::exchange(at, at + size), size);
    };
    for (auto& each : streams_) {
      each.tx.reset(take(send_ring_).data(), static_cast<std::uint32_t>(send_ring_));
      each.rx.reset(take(receive_ring).data(), receive_ring);
    }
    vtr::quic::connection_memory out;
    out.streams = streams_;
    out.keys = &keys_;
    out.previous_key = &previous_key_;
    for (std::size_t level = 0; level < vtr::quic::level_count; ++level) {
      out.sent[level] = level == 2 ? std::span(sent_) : std::span(early_[level]);
      out.ack_only[level] = acks_[level];
      out.crypto_tx[level] = take(crypto_out[level]);
      out.crypto_rx[level] = take(crypto_in[level]);
    }
    return out;
  }
  // Bytes that may come on all streams together before any is read.
  [[nodiscard]] static constexpr std::uint64_t window(std::size_t at_once) noexcept {
    return places(at_once) * receive_ring;
  }
  // A request's place is free again when the server has said that it has the request, which can be
  // after its answer.
  [[nodiscard]] static constexpr std::size_t requests(std::size_t at_once) noexcept {
    return at_once + at_once / 2 + 1;
  }

private:
  // With this side's control stream.
  static constexpr std::size_t places(std::size_t at_once) noexcept {
    return servers_streams + 1 + requests(at_once);
  }
  static constexpr std::uint32_t receive_ring = 64 * 1024;
  // Bytes of the handshake at each level: the hello, the finish and nothing go out; the server's
  // hello, its certificates and its tickets come.
  static constexpr std::array<std::size_t, 3> crypto_out{1024, 256, 64};
  static constexpr std::array<std::size_t, 3> crypto_in{2048, 16'384, 4096};
  static constexpr std::size_t handshake_room = 1024 + 256 + 64 + 2048 + 16'384 + 4096;

  std::vector<vtr::quic::detail::stream_slot> streams_;
  std::size_t send_ring_;
  std::array<std::array<vtr::quic::detail::sent_packet, 8>, 2> early_{};
  std::vector<vtr::quic::detail::sent_packet> sent_;
  std::array<std::array<vtr::quic::detail::ack_only_packet, 16>, 3> acks_{};
  vtr::quic::detail::early_keys keys_{};
  vtr::quic::packet_key previous_key_{};
  std::unique_ptr<std::byte[]> room_;
};

using trust = vtr::tls::detail::remembering_authenticator;
using quic_tls = vtr::quic::tls_client_session<one_of_each, trust, 16'384, 16, 1024>;

// All of one connection. It never moves.
template <class Socket>
struct quic_block {
  quic_block(Socket&& own, const vtr::io::ipv6_endpoint& server, vtr::exec::executor& on,
             std::size_t at_once, std::size_t request, const trust& whom,
             vtr::crypto::hmac_drbg& chance, vtr::tls::clock_ref clock, std::string_view name)
      : socket(std::move(own)), to(server), memory(at_once, request), checks(whom),
        tls({.random = chance,
             .clock = clock,
             .authenticator = checks,
             .server_name = name,
             .alpn = http3_id,
             .request_tickets = false,
             .cpu = cpu_for_ciphers()}),
        connection(memory.layout()), end{.connection = &connection,
                                         .loop = &on,
                                         .from = vtr::quic::to_path(server),
                                         .requests_held = quic_memory::requests(at_once)} {}

  Socket socket;
  datagrams handshake{};
  vtr::io::ipv6_endpoint to;
  quic_memory memory;
  trust checks;
  quic_tls tls;
  vtr::quic::connection connection;
  quic_end end;
};

// Why there is no connection. Throws, always: connect_error, or quic_refusal with the server's
// own code.
[[noreturn]] inline void raise_no_connection(const vtr::quic::connection& one,
                                             const trust& checks) {
  using vtr::tls::alert;
  using vtr::tls::connect_error;
  if (const auto refused = checks.why())
    vtr::tls::detail::raise_error(*refused);
  const vtr::quic::close_info& why = one.close_reason();
  if (why.version_negotiation)
    vtr::tls::detail::raise_error(connect_error::no_common_version);
  if (why.handshake_timeout || why.idle)
    vtr::raise<vtr::connection_failure>(vtr::net::connect_error::nobody_answers);
  const auto said = static_cast<alert>(why.code & 0xff);
  const bool by_tls = !why.app && why.code >= 0x100 && why.code <= 0x1ff;
  if (by_tls && (said == alert::protocol_version || said == alert::insufficient_security ||
                 said == alert::handshake_failure))
    vtr::tls::detail::raise_error(connect_error::no_common_version);
  // As CONNECTION_REFUSED, of a server that has no room.
  if (!why.local && !why.app && !by_tls && why.code != 0)
    vtr::raise<vtr::connection_failure>(
        static_cast<quic_refusal>(std::min<std::uint64_t>(why.code, 0xffff)));
  vtr::tls::detail::raise_error(why.local ? connect_error::broken : connect_error::refused);
}

} // namespace detail

// One connection. It is empty after a move.
template <class Socket>
class quic_way {
  using block = detail::quic_block<Socket>;

  // A datagram's arrival, as a stream says it.
  class [[nodiscard]] arrival {
    using below = decltype(std::declval<Socket&>().receive_from(
        std::declval<vtr::lease>(), std::declval<vtr::io::cancel_token>()));

  public:
    arrival(block& of, vtr::lease room, vtr::io::cancel_token stop)
        : of_(&of), below_(of.socket.receive_from(std::move(room), stop)) {}
    bool await_ready() { return below_.await_ready(); }
    auto await_suspend(std::coroutine_handle<> waiter) { return below_.await_suspend(waiter); }
    vtr::io::completion<std::size_t> await_resume() {
      auto got = below_.await_resume();
      if (!got.status)
        return {std::unexpected(got.status.error()), std::move(got.buffer)};
      of_->end.from = vtr::quic::to_path(got.status->source); // anybody can send one in between
      return {got.status->size, std::move(got.buffer)};
    }

  private:
    block* of_;
    below below_;
  };

public:
  explicit quic_way(std::unique_ptr<block> all) noexcept : all_(std::move(all)) {}

  [[nodiscard]] quic_end& end() const noexcept { return all_->end; }
  [[nodiscard]] vtr::io::ipv6_endpoint peer_endpoint() const noexcept { return all_->to; }

  // The next datagram; an empty one is no end. One that did not fit is cut, and the connection
  // drops it. What does not come at all is a value: canceled, no memory, an ICMP message.
  arrival read(vtr::lease room, vtr::io::cancel_token stop) {
    return {*all_, std::move(room), stop};
  }
  // Sends the bytes as one datagram.
  auto write(vtr::lease bytes, vtr::io::cancel_token stop) {
    return all_->socket.send_to(std::move(bytes), all_->to, stop);
  }

  // Says that the connection ends, unless the server has said it. It waits for the system to take
  // that, and for nobody's answer.
  vtr::task<void> goodbye() {
    vtr::quic::connection& one = all_->connection;
    one.close(vtr::http3::code(vtr::http3::error_code::no_error));
    std::array<std::byte, 1200> room;
    const auto last = one.send(room, all_->end.loop->now());
    if (last.size == 0)
      co_return;
    vtr::lease out = vtr::lease::borrow(room);
    out.commit(static_cast<std::uint32_t>(last.size));
    try {
      (void)co_await all_->socket.send_to(std::move(out), all_->to, {});
    } catch (const vtr::failure&) { // then the server finds it out by its idle time
      (void)0;
    }
  }
  void close() noexcept { all_->socket.close(); }
  // Datagrams that came to the socket when it was full, before close(). 0 where nobody tells it.
  [[nodiscard]] std::uint64_t datagrams_lost() const noexcept {
    if constexpr (requires { all_->socket.fd(); })
      return dropped_by(all_->socket.fd());
    else if constexpr (requires { all_->socket.datagrams_lost(); })
      return all_->socket.datagrams_lost();
    else
      return 0;
  }

private:
  std::unique_ptr<block> all_;
};

// A network whose every connection is one of QUIC to the server `name`, for at most `at_once`
// streams of requests with `request` bytes. All that it is given outlives it.
template <vtr::net::network Net>
class quic_network {
  using socket = typename Net::socket_type;
  using block = detail::quic_block<socket>;

public:
  using stream_type = quic_way<socket>;

  // Throws: connect_error (no_random_numbers).
  quic_network(Net& net, std::string_view name, const belief& whom, std::size_t at_once,
               std::size_t request)
      : net_(&net), name_(name), whom_(&whom), at_once_(at_once), request_(request),
        chance_(vtr::crypto::hmac_drbg::instantiate(
            {.entropy = vtr::random::entropy_ref(net.entropy())})) {
    if (!chance_ || !net.entropy().fill(reset_key_))
      vtr::tls::detail::raise_error(vtr::tls::connect_error::no_random_numbers);
  }
  quic_network(const quic_network&) = delete;
  quic_network& operator=(const quic_network&) = delete;

  [[nodiscard]] vtr::exec::executor& loop() noexcept { return net_->loop(); }
  // Of all handshakes that have ended, in whatever way.
  [[nodiscard]] const datagrams& in_handshakes() const noexcept { return in_handshakes_; }

  // Empty when it was stopped. Throws: as the network's bind, and connect_error: why the server's
  // certificate, or the connection, is refused.
  vtr::task<std::optional<stream_type>> connect(vtr::io::ipv6_endpoint to,
                                                vtr::io::cancel_token stop) {
    const vtr::quic::config how{
        .entropy = vtr::random::entropy_ref(net_->entropy()),
        .static_key = reset_key_,
        .cpu = cpu_for_ciphers(),
        .max_udp_payload_size = datagram_room,
        .max_data = detail::quic_memory::window(at_once_),
        .max_streams_bidi = 0, // a server opens none (RFC 9114 6.1)
        .max_streams_uni = detail::quic_memory::servers_streams,
    };
    auto all = std::make_unique<block>(socket_for(to), to, loop(), at_once_, request_,
                                       detail::trust(whom_->authorities, whom_->exactly), *chance_,
                                       vtr::tls::clock_ref(net_->wall_clock()), name_);
    if constexpr (requires { all->socket.fd(); })
      hold_more(all->socket.fd());
    else if constexpr (requires { all->socket.socket(); }) // Windows'
      hold_more(static_cast<std::intptr_t>(all->socket.socket()));
    vtr::quic::connection& one = all->connection;
    if (!one.connect(how, all->tls, vtr::quic::to_path(to), loop().now()))
      vtr::tls::detail::raise_error(vtr::tls::connect_error::no_random_numbers);
    const bool goes_on = co_await shake_hands(*all, stop);
    in_handshakes_.sent += all->handshake.sent;
    in_handshakes_.came += all->handshake.came;
    if (!goes_on)
      co_return std::nullopt;
    if (one.state() != vtr::quic::conn_state::established)
      detail::raise_no_connection(one, all->checks);
    co_return stream_type(std::move(all));
  }

private:
  [[nodiscard]] socket socket_for(const vtr::io::ipv6_endpoint& to) {
#ifdef _WIN32
    if constexpr (std::same_as<Net, vtr::net::system_network>)
      if (calls_machine())
        return connected_to(net_->port(), to);
#endif
    return net_->bind(own_side(to));
  }
  // On this computer a connection comes from the address that it goes to: each has some 28,000
  // ports.
  [[nodiscard]] static vtr::io::ipv6_endpoint own_side(const vtr::io::ipv6_endpoint& to) noexcept {
    const bool here = to.is_v4() ? to.v4().address().is_loopback() : to.address().is_loopback();
    if (here)
      return {to.address(), 0};
    return {to.is_v4() ? vtr::io::ipv6_address::mapped(vtr::io::ipv4_address::any())
                       : vtr::io::ipv6_address::any(),
            0};
  }

  // Until the handshake has ended, in whatever way. False when it was stopped.
  vtr::task<bool> shake_hands(block& all, vtr::io::cancel_token stop) {
    using state = vtr::quic::conn_state;
    vtr::quic::connection& one = all.connection;
    std::vector<std::byte> in(datagram_room);
    std::array<std::byte, 1200> out;
    while (!stop.requested()) {
      if (one.next_timeout() <= loop().now())
        one.on_timeout(loop().now());
      for (auto next = one.send(out, loop().now()); next.size != 0;
           next = one.send(out, loop().now())) {
        vtr::lease bytes = vtr::lease::borrow(out);
        bytes.commit(static_cast<std::uint32_t>(next.size));
        (void)co_await all.socket.send_to(std::move(bytes), all.to, stop);
        ++all.handshake.sent;
      }
      if (one.state() != state::handshaking)
        break;
      vtr::io::linked_cancel_source late(stop);
      const vtr::exec::executor::deadline limit(loop(), late.source(), one.next_timeout());
      auto got = co_await all.socket.receive_from(vtr::lease::borrow(in), late.token());
      all.handshake.came += got.status ? 1U : 0U;
      if (got.status)
        one.receive(got.buffer.bytes(), vtr::quic::to_path(got.status->source), 0, loop().now());
      else if (!late.token().requested()) // an ICMP message, or no memory: not again at once
        (void)co_await loop().sleep_for(vtr::time::milliseconds(1), stop);
    }
    co_return !stop.requested();
  }

  Net* net_;
  std::string_view name_;
  const belief* whom_;
  std::size_t at_once_;
  std::size_t request_;
  std::expected<vtr::crypto::hmac_drbg, vtr::crypto::error> chance_;
  std::array<std::byte, 32> reset_key_{};
  datagrams in_handshakes_{};
};

} // namespace load
