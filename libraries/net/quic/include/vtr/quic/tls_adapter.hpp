// The TLS 1.3 handshake of libraries/security/tls behind quic::tls_session (RFC 9001;
// decision 0063, 0075): the TLS client and server state machines in QUIC mode
// (tls::with_quic, vtr/tls/quic.hpp) carry their handshake messages in CRYPTO frames at each
// encryption level, hand their traffic secrets to the connection's packet protection, and
// carry the transport parameters in the quic_transport_parameters extension (0x39).
// Middlebox compatibility mode is never used, ALPN is required, a TLS KeyUpdate is refused
// and 0-RTT is neither offered nor accepted (README "Not supported").
//
//   tls_client_session<P, Authenticator, ...>  a client: tls::client over with_quic<P>
//   tls_server_session<P, Signer, ...>         a server: tls::server over with_quic<P>, or
//                                              over P when P is tls::with_quic_option<...>
//
// P is an ordinary TLS provider (provider.hpp); its suites must be among QUIC's (all three TLS 1.3
// suites are). A composition that also serves TLS over TCP gives both sides
// tls::with_quic_option<P> (decision 0217): its tls::server<P, Signer> is then this session's, and
// the handshake's state machine is linked once. The session owns its handshake storage, each a
// template parameter with a default:
//   Reassembly  the largest message received, split across CRYPTO frames (the server's
//               Certificate on a client, 16384; a ClientHello on a server, 4096)
//   Scratch     the largest message written. Client: its ClientHello, Ticket + 1024 (room
//               for a kept ticket of Ticket bytes, our transport parameters, ALPN, SNI and
//               a key share); a resumed session whose ClientHello does not fit is not
//               offered, and the handshake is a full one (review P11T-2), so a server
//               cannot stop the client from reconnecting with a large ticket. Server: its
//               Certificate, 8192
//   Params      the peer's transport parameters (1024); more is CRYPTO_ERROR
//               internal_error
//   Ticket      client: the largest NewSessionTicket kept for resumption (1024; vtr's
//               server issues at most 512); a larger one is not kept (ticket() stays null)
// The server's whole Handshake flight (EncryptedExtensions, Certificate, CertificateVerify,
// Finished) is written in one call into the connection's CRYPTO send buffer of that level:
// it must also fit the connection's CryptoBuffer (8192 by default, as Scratch), or the
// handshake fails with internal_error (review P11T-7). Headers only: a composition that
// names neither links none of it, and one side links none of the other.
//
// A server endpoint makes one session per connection slot through its tls_factory; a slot
// reused needs a fresh session (`reset()`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/quic/tls.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/quic.hpp>
#include <vtr/tls/server.hpp>

namespace vtr::quic {

namespace detail {

// A client's: P in QUIC mode. A server's: the same, but P itself when it already has
// with_quic_option (decision 0217), so a server over TCP and this session share one
// tls::server type.
template <class P>
using quic_provider = std::conditional_t<tls::is_quic<P>, P, tls::with_quic<P>>;
template <class P>
using server_provider = std::conditional_t<tls::quic_capable<P>, P, tls::with_quic<P>>;

static_assert(static_cast<int>(tls::quic_level::initial) == static_cast<int>(level::initial) &&
              static_cast<int>(tls::quic_level::handshake) == static_cast<int>(level::handshake) &&
              static_cast<int>(tls::quic_level::application) ==
                  static_cast<int>(level::application));

// What both sides share: the bridge from tls::quic_handler to the connection's sink.
template <class Machine, std::size_t Reassembly, std::size_t Scratch, std::size_t Params>
class tls_bridge : public tls_session, private tls::quic_handler {
public:
  void set_transport_parameters(std::span<const std::byte> encoded) noexcept override {
    machine().set_quic(*this, encoded);
  }

  tls_status provide(level l, std::span<const std::byte> data,
                     handshake_sink& sink) noexcept override {
    sink_ = &sink;
    const auto r = machine().provide(static_cast<tls::quic_level>(l), data, std::span(scratch_));
    sink_ = nullptr;
    return status(r);
  }

  std::span<const std::byte> peer_transport_parameters() const noexcept override {
    return std::span(params_.data(), params_len_);
  }

  bool complete() const noexcept override { return machine_ && machine_->connected(); }

  // The TLS state machine (alpn(), resumed(), cipher_suite(), ...).
  Machine& machine() noexcept { return *machine_; }
  const Machine& machine() const noexcept { return *machine_; }

protected:
  template <class Config>
  void make(const Config& c) noexcept {
    machine_.emplace(c, std::span(reassembly_));
    params_len_ = 0;
  }

  tls_status status(const tls::result<void>& r) const noexcept {
    if (r)
      return tls_status::ok();
    if (machine_->protocol_violation())
      return tls_status::protocol_violation();
    return tls_status::fail(static_cast<std::uint8_t>(r.error()));
  }

  handshake_sink* sink_ = nullptr;
  std::array<std::byte, Scratch> scratch_{};

  ~tls_bridge() = default;

private:
  bool handshake_data(tls::quic_level l, std::span<const std::byte> m) noexcept override {
    return sink_ != nullptr && sink_->write_handshake(static_cast<level>(l), m);
  }
  bool secret(tls::quic_level l, bool write, std::uint16_t suite,
              std::span<const std::byte> s) noexcept override {
    if (sink_ == nullptr)
      return false;
    const auto cs = static_cast<cipher_suite>(suite);
    return write ? sink_->set_write_secret(static_cast<level>(l), cs, s)
                 : sink_->set_read_secret(static_cast<level>(l), cs, s);
  }
  bool peer_parameters(std::span<const std::byte> body) noexcept override {
    if (body.size() > Params)
      return false;
    std::memcpy(params_.data(), body.data(), body.size());
    params_len_ = body.size();
    return true;
  }

  std::optional<Machine> machine_;
  std::array<std::byte, Reassembly> reassembly_{};
  std::array<std::byte, Params> params_{};
  std::size_t params_len_ = 0;
};

} // namespace detail

template <tls::tls_provider P, tls::authenticator A = tls::x509_authenticator<typename P::schemes>,
          std::size_t Reassembly = 16384, std::size_t Ticket = 1024,
          std::size_t Scratch = Ticket + 1024, std::size_t Params = 1024>
class tls_client_session final : public detail::tls_bridge<tls::client<detail::quic_provider<P>, A>,
                                                           Reassembly, Scratch, Params> {
public:
  using provider = detail::quic_provider<P>;
  using config = tls::client_config<provider, A>;

  // `c` (with what it refers to) must outlive the session; its alpn must not be empty.
  explicit tls_client_session(const config& c) noexcept { this->make(c); }

  tls_status start(handshake_sink& sink) noexcept override {
    this->sink_ = &sink;
    const auto r = this->machine().start(std::span(this->scratch_));
    this->sink_ = nullptr;
    if (!r)
      return tls_status::fail(static_cast<std::uint8_t>(r.error()));
    return tls_status::ok();
  }

  // The session of the last NewSessionTicket, with its ticket bytes (a copy this object
  // holds, so the session is usable until the next ticket or the object dies); nullptr
  // before one arrives or when its bytes do not fit `Ticket`.
  [[nodiscard]] const tls::session* ticket() const noexcept {
    return session_ ? &*session_ : nullptr;
  }

private:
  void ticket(std::span<const std::byte> bytes) noexcept override {
    session_.reset();
    if (bytes.size() > Ticket)
      return;
    std::memcpy(ticket_.data(), bytes.data(), bytes.size());
    session_.emplace(this->machine().ticket().clone());
    session_->ticket = std::span<const std::byte>(ticket_.data(), bytes.size());
  }

  std::array<std::byte, Ticket> ticket_{};
  std::optional<tls::session> session_;
};

template <tls::tls_provider P, tls::tls_signer Signer, std::size_t Reassembly = 4096,
          std::size_t Scratch = 8192, std::size_t Params = 1024>
class tls_server_session final
    : public detail::tls_bridge<tls::server<detail::server_provider<P>, Signer>, Reassembly,
                                Scratch, Params> {
public:
  using provider = detail::server_provider<P>;
  using config = tls::server_config<provider, Signer>;

  // `c` (with what it refers to) must outlive the session; its alpn must not be empty.
  explicit tls_server_session(const config& c) noexcept : cfg_(&c) { this->make(c); }

  // A fresh handshake, for a connection slot used again.
  void reset() noexcept { this->make(*cfg_); }

  tls_status start(handshake_sink&) noexcept override { return tls_status::ok(); }

private:
  const config* cfg_;
};

} // namespace vtr::quic
