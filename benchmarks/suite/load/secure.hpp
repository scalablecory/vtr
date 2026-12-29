// Connections by TLS for the worker, and whom to believe on them: the authorities of this system,
// or what the person who runs the tool named with --trust. No server is taken for whom neither
// vouches.
#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/x509/pem.hpp>
#if defined(__x86_64__)
#include <vtr/x86_64/crypto_features.hpp>
#elif defined(__aarch64__)
#include <vtr/aarch64/crypto_features.hpp>
#endif

#include "target.hpp"

namespace load {

// Whom to believe. The first look at the server settles it; then all threads read it.
struct belief {
  vtr::x509::certificate_list authorities;
  // The server's own certificate: when it is given, no other is taken. Of a file that --trust
  // names it is the first one, until the server shows another: then the file is of authorities.
  vtr::tls::exact_certificate exactly;

  [[nodiscard]] bool empty() const noexcept { return authorities.size() == 0 && !exactly.given(); }
  // The server's certificate is not `exactly`. False when there is nobody else to ask.
  bool ask_authorities() noexcept {
    if (authorities.size() == 0 || !exactly.given())
      return false;
    exactly = {};
    return true;
  }
};

// The certificates in `text`, which is that of the file `name`. The error is a line for the person
// who named it.
[[nodiscard]] std::expected<belief, std::string> read_belief(std::string_view name,
                                                             std::string_view text);
// What --trust has: a file, or a fingerprint. Empty for no words.
[[nodiscard]] std::expected<belief, std::string> read_trust(const std::string& typed);

// What the protocols are called when the two sides choose one (ALPN).
inline constexpr std::string_view http1_id[] = {"http/1.1"};
inline constexpr std::string_view http2_id[] = {"h2"};
inline constexpr std::string_view http3_id[] = {"h3"};

// The one cipher and the one key exchange that servers are offered, so that all of them are
// measured with the same work. report() names what stands here.
using one_of_each =
    vtr::tls::provider<vtr::tls::suite_list<vtr::tls::aes_128_gcm_sha256>,
                       vtr::tls::group_list<vtr::tls::x25519>, vtr::tls::default_schemes>;
inline constexpr std::string_view agreed_on = "TLS_AES_128_GCM_SHA256 and X25519";

template <class Stream>
using secure_stream = vtr::tls::secure_stream<Stream, one_of_each>;

// What this computer's processor has for that cipher. In portable code it is nine tenths of the
// tool's work by HTTP/3.
[[nodiscard]] inline vtr::crypto::cpu_features cpu_for_ciphers() noexcept {
#if defined(__x86_64__)
  return vtr::x86_64::crypto_features();
#elif defined(__aarch64__)
  return vtr::aarch64::crypto_features();
#else
  return {};
#endif
}

// How a connection to a server is made secure that is offered nothing but `speaks`. `whom`
// outlives the options.
[[nodiscard]] inline vtr::tls::connect_options secure_options(const belief& whom, protocol speaks) {
  vtr::tls::connect_options out;
  out.authorities = whom.authorities;
  out.exactly = whom.exactly;
  out.alpn = speaks == protocol::http2 ? http2_id : http1_id;
  out.cpu = cpu_for_ciphers();
  return out;
}

// TLS over `way` with the server `name`, to which nothing but `speaks` is offered. Empty when it
// was stopped. Throws: as tls::over. `whom` and `name` outlive the task.
template <vtr::net::network Net>
vtr::task<std::optional<secure_stream<typename Net::stream_type>>>
secured(Net& net, typename Net::stream_type way, std::string_view name, const belief& whom,
        protocol speaks, vtr::io::cancel_token stop) {
  co_return co_await vtr::tls::over<one_of_each>(net, std::move(way), name,
                                                 secure_options(whom, speaks), stop);
}
// Whether the server has chosen `speaks`. One that chooses nothing speaks HTTP/1.1.
template <class Stream>
[[nodiscard]] bool agreed(const Stream& safe, protocol speaks) noexcept {
  return speaks == protocol::http1 || safe.alpn() == http2_id[0];
}

// A network whose every connection is a secure one to the server `name`, on which it speaks
// `speaks`, for a worker. All that it is given outlives it.
template <vtr::net::network Net>
class secure_network {
public:
  using stream_type = secure_stream<typename Net::stream_type>;

  secure_network(Net& net, std::string_view name, const belief& whom,
                 protocol speaks = protocol::http1) noexcept
      : net_(&net), name_(name), whom_(&whom), speaks_(speaks) {}

  [[nodiscard]] vtr::exec::executor& loop() noexcept { return net_->loop(); }
  // Empty when it was stopped, or the server does not speak that any more. Throws: as the network's
  // own, and as tls::over.
  vtr::task<std::optional<stream_type>> connect(vtr::io::ipv6_endpoint to,
                                                vtr::io::cancel_token stop) {
    auto way = co_await net_->connect(to, stop);
    if (!way)
      co_return std::nullopt;
    auto safe = co_await secured(*net_, std::move(*way), name_, *whom_, speaks_, stop);
    if (safe && !agreed(*safe, speaks_))
      co_return std::nullopt;
    co_return safe;
  }

private:
  Net* net_;
  std::string_view name_;
  const belief* whom_;
  protocol speaks_;
};

} // namespace load
