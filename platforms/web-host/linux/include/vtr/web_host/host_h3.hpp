// The Linux host's part for web::h3 (decision 0125 item 8), which <vtr/web/h3.hpp> includes: the
// secure server's HTTP/3 side (host_https.hpp's h3_side_of), a UDP socket on io_uring at the HTTPS
// port (`--https-port N`, else the option's; dual-stack with web::ipv6; its connections
// `--h3-connections N`, else the option's) and the web_host::h3_side over it, its DRBG and QUIC
// keys from getrandom(2), its clock the wall clock; the side, like the TLS server, is static. `run`
// picks it when the set has web::h3 beside web::https.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/hold_datagrams.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web_host/host_https.hpp>
#include <vtr/web_host/https_h3.hpp>

namespace vtr::web::linux_host {

// The HTTP/3 side of the secure server (the header comment), dual-stack with `V6`.
template <bool V6>
class linux_h3_side {
public:
  using socket_type = std::conditional_t<V6, uring::legacy::udp6_socket, uring::legacy::udp_socket>;
  using side_type = web_host::h3_side<socket_type, exec::executor>;

  // The h3 option among `options` must outlive the side.
  template <class... Options>
  explicit linux_h3_side(std::tuple<const Options&...> options) noexcept
      : option_(&std::get<const h3&>(options)), h2_(web_host::has_option<h2, Options...>) {}

  // Binds UDP `port` and builds the side over `credentials` (which must outlive it); false
  // when the port cannot be bound.
  bool open(uring::ring& ring, std::uint16_t port, const tls_credentials& credentials) {
    auto bound = bind(ring, port);
    if (!bound) {
      std::fprintf(stderr, "cannot bind UDP port %u\n", unsigned{port});
      return false;
    }
    // Said once, at the start, and not when datagrams are already lost.
    char room[240];
    const std::string_view fewer =
        uring::hold_datagrams(bound->fd(), web_host::h3_datagrams_held, room);
    if (!fewer.empty())
      std::fprintf(stderr, "HTTP/3: %.*s\n", static_cast<int>(fewer.size()), fewer.data());
    static random::getrandom_source entropy; // the DRBG reseeds from it
    static unix_clock wall;
    h3 option = *option_; // --h3-connections replaces the application's count
    if (settings.h3_connections != 0)
      option.connections = settings.h3_connections;
    static side_type side(credentials, random::entropy_ref(entropy), tls::clock_ref(wall), option,
                          bound->local_endpoint().port(), h2_);
    side.socket.emplace(std::move(*bound));
    side_ = &side;
    return true;
  }
  // Closes the UDP socket open took from the ring.
  void close() noexcept {
    if (side_ != nullptr)
      side_->socket.reset();
  }
  // The serving lines of HTTP/3 (hello_linux_test.py reads them: change both).
  void announce() const { print_serving<V6>("h3", side_->socket->local_endpoint().port()); }
  [[nodiscard]] side_type& side() const noexcept { return *side_; }
  // The service, for its counters; null until open has built it.
  [[nodiscard]] const auto* service() const noexcept {
    return side_ != nullptr ? &side_->service : nullptr;
  }

private:
  static auto bind(uring::ring& ring, std::uint16_t port) {
    if constexpr (V6)
      return uring::legacy::bind(ring, io::ipv6_endpoint{io::ipv6_address::any(), port});
    else
      return uring::legacy::bind(ring, io::ipv4_endpoint{io::ipv4_address::any(), port});
  }

  const h3* option_;
  bool h2_;                   // HTTP/2 is served too: the plain port announces it
  side_type* side_ = nullptr; // from open
};

// With web::h3: the secure server holds a linux_h3_side.
template <bool V6>
struct h3_side_of<V6, true> {
  using type = linux_h3_side<V6>;
};

} // namespace vtr::web::linux_host
