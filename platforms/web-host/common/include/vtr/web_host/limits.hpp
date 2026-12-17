// The connection limit every web host's server shares (application.hpp's HTTP server,
// https.hpp's budget over HTTP and HTTPS) when the application passes no
// web::connection_limit (options.hpp), in a header of its own so that a composition using
// the HTTPS server alone reaches no router or fetcher header.
#pragma once

namespace vtr::web_host {

// Connections served at once when the application sets no limit (web::connection_limit);
// a further one gets 503 (or, on the TLS port, is closed).
inline constexpr unsigned default_connection_limit = 32;

} // namespace vtr::web_host
