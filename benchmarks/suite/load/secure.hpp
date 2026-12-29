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
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/x509/pem.hpp>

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

// What HTTP/1.1 is called when the two sides choose a protocol (ALPN).
inline constexpr std::string_view http11[] = {"http/1.1"};

// TLS over `way` with the server `name`, for HTTP/1.1. Empty when it was stopped. Throws: as
// tls::over. `whom` and `name` outlive the task.
template <vtr::net::network Net>
vtr::task<std::optional<vtr::tls::secure_stream<typename Net::stream_type>>>
secured(Net& net, typename Net::stream_type way, std::string_view name, const belief& whom,
        vtr::io::cancel_token stop) {
  vtr::tls::connect_options options;
  options.authorities = whom.authorities;
  options.exactly = whom.exactly;
  options.alpn = http11;
  co_return co_await vtr::tls::over(net, std::move(way), name, options, stop);
}

// A network whose every connection is a secure one to the server `name`, for a worker. All that it
// is given outlives it.
template <vtr::net::network Net>
class secure_network {
public:
  using stream_type = vtr::tls::secure_stream<typename Net::stream_type>;

  secure_network(Net& net, std::string_view name, const belief& whom) noexcept
      : net_(&net), name_(name), whom_(&whom) {}

  [[nodiscard]] vtr::exec::executor& loop() noexcept { return net_->loop(); }
  // Empty when it was stopped. Throws: as the network's own, and as tls::over.
  vtr::task<std::optional<stream_type>> connect(vtr::io::ipv6_endpoint to,
                                                vtr::io::cancel_token stop) {
    auto way = co_await net_->connect(to, stop);
    if (!way)
      co_return std::nullopt;
    co_return co_await secured(*net_, std::move(*way), name_, *whom_, stop);
  }

private:
  Net* net_;
  std::string_view name_;
  const belief* whom_;
};

} // namespace load
