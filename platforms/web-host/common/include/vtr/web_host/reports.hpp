// Where a host's resolver and TLS server report to the event log (decision 0108 item 24),
// without a dependency on `log`: two hooks, each a context and function pointers, which the
// host's event-log part sets for the time it runs and clears when it ends. A resolver or
// server calls a hook's function only when it is set; with no event log the hooks stay
// empty (zero-initialized, so no initializer runs), and only the test of the pointer
// remains in the resolver's and the server's paths.
//
// The resolver's type is part of `web::fetcher`'s, which application handlers name, so it
// cannot depend on whether the event log is selected; the hooks are how it reports anyway.
// One process or image runs one host, so the hooks are per program; a twin test that runs
// several environments runs them one after another, each part clearing the hooks it set.
// Called on the host's core only. reported_resolver.hpp is the Linux and simulated hosts'
// resolver that reports through the DNS hook.
#pragma once

#include <cstdint>
#include <string_view>

namespace vtr::dns {
struct result; // <vtr/dns/resolver.hpp>
} // namespace vtr::dns

namespace vtr::web_host {

// A lookup's answer, from the host's resolver: `name` as asked, `type` its record type.
struct dns_reports {
  void* context = nullptr;
  void (*answered)(void* context, const char* name, std::uint16_t type,
                   const dns::result& answer) noexcept = nullptr;
};

// A TLS handshake's end, from the host's HTTPS server: the server name and ALPN protocol
// the client chose (empty when none), or the alert that ended it (`alert` 0 and
// `has_alert` false when it ended without one: a timeout, the transport, a stop).
struct tls_reports {
  void* context = nullptr;
  void (*handshake)(void* context, std::string_view server_name,
                    std::string_view alpn) noexcept = nullptr;
  void (*failed)(void* context, bool has_alert, std::uint8_t alert,
                 bool from_peer) noexcept = nullptr;
};

// The program's hooks (the header comment). Set and cleared by the host's event-log part.
inline dns_reports dns_hook{};
inline tls_reports tls_hook{};

// Tells the DNS hook of an answer, when it is set.
inline void report_answer(const char* name, std::uint16_t type,
                          const dns::result& answer) noexcept {
  if (dns_hook.answered != nullptr)
    dns_hook.answered(dns_hook.context, name, type, answer);
}

} // namespace vtr::web_host
