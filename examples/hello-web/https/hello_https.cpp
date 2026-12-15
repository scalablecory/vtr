// hello.cpp's table on HTTP and HTTPS: what an application adds to ask for HTTPS (decision
// 0103), shown without changing hello.cpp. The one route table is served on the host's
// HTTP port and on 443 (the Linux host's --https-port N), over HTTP/1.1 and HTTP/2 (ALPN,
// web::h2, decision 0108 item 14), on a certificate the host makes at start (web::https{}
// without credentials: a key from its entropy, self-signed, naming its address and its
// mDNS name if it has one; decision 0108 items 18 and 19). The host prints the
// certificate's SHA-256 fingerprint and its key's pin on its console, and /cert serves
// them, so a client can pin it.
//
// hello.cpp defines app_main; it is included here with that entry renamed, so this file's
// app_main is the one the host calls. An application written for HTTPS would just pass the
// web::https argument in its own app_main; hello.cpp's /now takes the NTP clock, so this
// passes web::ntp as hello.cpp's does.
#include <cstring>
#include <string_view>
#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>

namespace vtr::platform {
int hello_plain_main() noexcept; // hello.cpp's app_main, renamed below
} // namespace vtr::platform

#define app_main hello_plain_main
#include "../hello.cpp"
#undef app_main

// The certificate's fingerprint and its key's pin, one per line ("sha256 AB:CD:...",
// "pin sha256//...": curl's --pinnedpubkey takes the second).
std::string_view cert(const web::tls_identity& id, web::arena& arena) {
  constexpr std::string_view sha = "sha256 ", pin = "\npin ";
  const std::string_view fingerprint = id.fingerprint(), key = id.pin();
  const std::size_t size = sha.size() + fingerprint.size() + pin.size() + key.size() + 1;
  char* out = static_cast<char*>(arena.allocate(size, 1));
  if (out == nullptr)
    return "no room\n";
  char* at = out;
  for (const std::string_view part : {sha, fingerprint, pin, key, std::string_view("\n")}) {
    std::memcpy(at, part.data(), part.size());
    at += part.size();
  }
  return {out, size};
}

using https_api = web::routes<api, web::get<"/cert", cert>>;

int vtr::platform::app_main() noexcept {
  return web::run<https_api>(web::https{}, web::h2{}, web::ntp("pool.ntp.org"), store{},
                             web::tls_identity{});
}
