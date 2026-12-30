// The UEFI host's part for web::h3 (decision 0125 item 8), which <vtr/web/h3.hpp> includes:
// the HTTPS part's HTTP/3 side (uefi_https.hpp's h3_side_of), web_host::h3_side over the
// stack's UDP socket at https::port (dual-stack with web::ipv6), its DRBG and QUIC keys from
// the image's entropy and its clock the time since power-on; like the TLS server it lives as
// the image. The option adds a UDP socket to the stack's limits (web::h3::needs). Its own
// part holds nothing and refuses a set without web::https. An image that does not ask for
// HTTP/3 includes none of this, and links no QUIC, QPACK or HTTP/3.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/web_host/https_h3.hpp>
#include <vtr/web_host/native_h3.hpp>
#include <vtr/web_host/uefi_https.hpp>

namespace vtr::web::uefi_host {

// With web::h3: the HTTPS part holds a pointer to the image's h3_side, built and bound at
// the first make (called once per image; a panic when the port cannot be bound).
template <class Context>
struct h3_side_of<Context, true> {
  using side_type = web_host::h3_side<web_host::native_h3_socket<Context::dual>, exec::executor>;
  using type = side_type*;

  // `credentials` must live as the image (the HTTPS part's, or its self-signed identity's).
  static type make(const Context& context, const tls_credentials& credentials) noexcept {
    using https_type = typename Context::https_type;
    const std::uint16_t port = context.template option<https_type>().port;
    // The service reads the clock: it lives as the image.
    static web_host::uptime_clock<exec::executor> clock{&context.running.ex};
    static side_type side(credentials, random::entropy_ref(image_entropy()), tls::clock_ref(clock),
                          context.template option<web::h3>(), port, Context::template has<web::h2>);
    auto bound = web_host::bind_native_h3<Context::dual>(context.running.stack, port);
    if (!bound)
      vtr::panic("web::h3: cannot bind the HTTPS port on UDP");
    side.socket.emplace(std::move(*bound));
    return &side;
  }
};

// web::h3's part (the header comment).
template <class Context>
class option_part<h3, Context> {
public:
  static_assert(Context::secure, "web::h3 needs web::https in the same set");
  explicit option_part(const Context&) noexcept {}
};

} // namespace vtr::web::uefi_host
