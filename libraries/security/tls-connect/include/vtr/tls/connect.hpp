// A secure connection to a server, by its name (decision 0261, D):
//
//   auto mail = co_await tls::connect(net, "imap.example", 993);
//
// It looks the name up, connects, and speaks TLS 1.3 with who answers. The server has to show a
// certificate for that name, in its dates, from an authority that this system trusts, or, with
// the option `exactly`, one certificate that the program has. Nothing turns that off. What comes
// back is an io::byte_stream (vtr/tls/secure_stream.hpp).
//
// All of it has one time limit, `within`. What fails is thrown with the step that failed:
// net::connect_error until there is a connection, then tls::connect_error.
//
// The next step down: `tls::over` for a connection that is open already (STARTTLS, a proxy),
// then tls-stream, where every buffer is the program's.
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect_error.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/exact_certificate.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/tls/secure_stream.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/system_trust.hpp>

namespace vtr::tls {

// A list of certificates that owns them, as x509::certificate_list.
template <class List>
concept owned_certificates = requires(const List& list) {
  { list.certificates() } -> std::same_as<std::span<const x509::certificate>>;
};

// Whom to believe, as an option: the certificates of a list or of a span, which live until the
// call has ended. Without any, those that the network's system trusts. Of a system's list that
// the program keeps, give the list: its span no longer knows whom the system distrusts, and
// lacks the authorities that count only for certificates from before a date.
class trust {
public:
  trust() noexcept = default;
  template <owned_certificates List>
  trust(const List& list) noexcept : given_(list) {}
  template <owned_certificates List>
  trust(const List&& list) = delete; // it would be gone before the server answers
  trust(std::span<const x509::certificate> list) noexcept : given_(list) {}
  [[nodiscard]] const std::optional<x509::trusted_view>& given() const noexcept { return given_; }

private:
  std::optional<x509::trusted_view> given_;
};

// The time of day, as an option: any object with `unix_ms()`, which lives until the call has
// ended. Without one, the network's.
class time_source {
public:
  time_source() noexcept = default;
  template <wall_clock Clock>
    requires(!std::same_as<Clock, time_source>)
  time_source(Clock& clock) noexcept : given_(clock_ref(clock)) {}
  [[nodiscard]] const std::optional<clock_ref>& given() const noexcept { return given_; }

private:
  std::optional<clock_ref> given_;
};

// The options of a secure connection. Each has a default.
struct connect_options {
  time::duration within = time::seconds(30); // for all of it: name, connection and handshake
  trust authorities = {};
  // The server's own certificate, when it made it itself: it and no other is accepted, in place
  // of what the authorities say. Its bytes, or its SHA-256 fingerprint as text ("AB:CD:...").
  exact_certificate exactly = {};
  time_source clock = {};
  // What the client can speak, the favorite first (ALPN, RFC 7301), as {"h2", "http/1.1"}; the
  // stream's `alpn()` says what the server chose. The texts outlive the stream.
  std::span<const std::string_view> alpn = {};
  // What this computer's processor has for ciphers, as hal/x86_64's crypto_features() reads it.
  // Without it AES runs in portable code, which is much slower.
  crypto::cpu_features cpu = {};
};

// A network whose system has a list of authorities.
template <class Network>
concept knows_authorities = requires(Network& net) {
  { net.authorities() } -> owned_certificates;
};
// A network whose system knows the time of day.
template <class Network>
concept knows_time = requires(Network& net) {
  { net.wall_clock().unix_ms() } -> std::convertible_to<std::uint64_t>;
};

} // namespace vtr::tls

#include <vtr/tls/detail/connect_steps.hpp>

namespace vtr::tls {

// TLS over `stream`, a connection that is open already, with the server `name`. The stream goes
// into the result, and is closed when there is none. `net` gives the loop, the random numbers
// and what `options` leaves out; `name` and what the options look into are read until the task
// has ended. With a token the task gives a std::optional, empty when it was stopped.
// Throws tls::connect_error: authentication_failure for a certificate; connection_failure
// (cut_off, refused, timed_out); protocol_failure (not_tls, no_common_version, broken);
// invalid_argument (bad_name); state_conflict (no_authorities, no_clock, clock_not_set) for what
// this machine lacks; out_of_space (no_memory); io_failure (no_random_numbers). In place of
// timed_out net::connect_error (no_cable, no_address, not_running), when the network knows that
// it was that. And what `net.authorities()` throws.
//
// To offer the server fewer ciphers or key exchanges than all, name them (vtr/tls/provider.hpp):
//   using only = tls::provider<tls::suite_list<tls::aes_128_gcm_sha256>,
//                              tls::group_list<tls::x25519>, tls::default_schemes>;
//   auto stream = co_await tls::over<only>(net, std::move(way), "server.example");
template <tls_provider Provider = default_provider, net::network Network,
          io::converted_stream Stream>
task<std::optional<secure_stream<Stream, Provider>>>
over(Network& net, Stream stream, std::string_view name, connect_options options,
     io::cancel_token stop) {
  auto made = co_await io::within(net.loop(), options.within, stop, [&](io::cancel_token end) {
    return detail::shake_hands<Provider>(net, std::move(stream), name, options, end);
  });
  if (!made && !stop.requested())
    detail::raise_too_late(net);
  co_return made;
}
template <tls_provider Provider = default_provider, net::network Network,
          io::converted_stream Stream>
task<secure_stream<Stream, Provider>> over(Network& net, Stream stream, std::string_view name,
                                           connect_options options = {}) {
  return detail::never_stopped(over<Provider>(net, std::move(stream), name, options, {}));
}

// A secure connection to `host` at `port`, looked up by `names`. As `over`, for the rest.
// Throws: as over; as net::connect.
template <net::network Network, class Names>
task<std::optional<secure_stream<typename Network::stream_type>>>
connect(Network& net, Names& names, std::string_view host, std::uint16_t port,
        connect_options options, io::cancel_token stop) {
  auto made = co_await io::within(net.loop(), options.within, stop, [&](io::cancel_token end) {
    return detail::connect_and_shake(net, names, host, port, options, end);
  });
  if (!made && !stop.requested())
    detail::raise_too_late(net);
  co_return made;
}
template <net::network Network, class Names>
task<secure_stream<typename Network::stream_type>>
connect(Network& net, Names& names, std::string_view host, std::uint16_t port,
        connect_options options = {}) {
  return detail::never_stopped(connect(net, names, host, port, options, {}));
}

// The same, with the names as this system finds them.
template <net::network Network>
task<std::optional<secure_stream<typename Network::stream_type>>>
connect(Network& net, std::string_view host, std::uint16_t port, connect_options options,
        io::cancel_token stop) {
  detail::own_names<Network> names{&net};
  co_return co_await connect(net, names, host, port, options, stop);
}
template <net::network Network>
task<secure_stream<typename Network::stream_type>>
connect(Network& net, std::string_view host, std::uint16_t port, connect_options options = {}) {
  return detail::never_stopped(connect(net, host, port, options, {}));
}

} // namespace vtr::tls
