// hello.cpp's table on HTTP and HTTPS: what an application adds to ask for HTTPS (decision
// 0103), shown without changing hello.cpp. The one route table is served on the host's
// HTTP port and on 443 (the Linux host's --https-port N), with the web-app's public TEST
// credentials (examples/web-app/test_credentials.hpp: a leaf for vtr.local and its
// intermediate, the root in examples/web-app/tests/test_ca.pem). Never deploy them.
//
// hello.cpp defines app_main; it is included here with that entry renamed, so this file's
// app_main is the one the host calls. An application written for HTTPS would just pass the
// web::https argument in its own app_main; hello.cpp's /now takes the NTP clock, so this
// passes web::ntp as hello.cpp's does.
#include <cstdint>
#include <span>
#include <vtr/web/https.hpp>

#include "../../web-app/test_credentials.hpp"

namespace vtr::platform {
int hello_plain_main() noexcept; // hello.cpp's app_main, renamed below
} // namespace vtr::platform

#define app_main hello_plain_main
#include "../hello.cpp"
#undef app_main

int vtr::platform::app_main() noexcept {
  namespace credentials = web_app::credentials;
  // The chain the server sends, leaf first; it must outlive the server.
  static const std::span<const std::byte> chain[] = {
      std::as_bytes(std::span(credentials::leaf)),
      std::as_bytes(std::span(credentials::intermediate))};
  const std::span<const std::byte, 32> key =
      std::as_bytes(std::span<const std::uint8_t, 32>(credentials::key));
  return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)},
                       web::ntp("pool.ntp.org"), store{});
}
