// The connection limit every web host's server shares (application.hpp's HTTP server,
// https.hpp's budget over HTTP and HTTPS) when the application passes no
// web::connection_limit (options.hpp), in a header of its own so that a composition using
// the HTTPS server alone reaches no router or fetcher header.
#pragma once

namespace vtr::web_host {

// Connections served at once when the application sets no limit (web::connection_limit), on every
// host but Linux's, which serves as many as it has descriptors for; a further one gets 503 (or, on
// the TLS port, is closed).
inline constexpr unsigned default_connection_limit = 32;

// The share of the connection limit each of https_server's two listeners is guaranteed
// (at most a quarter of it: reserve_for).
inline constexpr unsigned listener_reserve = 8;
static_assert(4 * listener_reserve <= default_connection_limit);

// The reserve of each listener under a limit of `connections`: listener_reserve, or a
// quarter of the limit when that is fewer, so a small limit still serves both ports.
constexpr unsigned reserve_for(unsigned connections) noexcept {
  return connections / 4 < listener_reserve ? connections / 4 : listener_reserve;
}

} // namespace vtr::web_host
