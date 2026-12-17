// HTTPS for the M1 web application (M4): the TLS builds of every composition serve plain
// HTTP on one listener (port 80) and HTTPS with TLS 1.3 on another (port 443) at once, from
// the same handler, under one connection budget, through the web host's server
// (<vtr/web_host/https.hpp>, decision 0103): the budget, the TLS slots, the handshake
// deadline and the counters are the host's, and what is left here is the app's names for
// them. The credentials are the composition's (credentials_check.hpp and the header
// VTR_WEB_APP_TLS_CREDENTIALS names on UEFI and in the twin; files on Linux).
//
// Only the TLS builds include this header. An env selects HTTPS by providing
//   https()            an https_server<Listener>
//   https_listener()   the io::stream_listener on port 443
// and app.hpp then runs https_server::serve() in place of http::serve; without them (the
// plaintext builds) none of this is instantiated, and their footprint gates check that no
// TLS, X.509 or DRBG code is linked.
#pragma once

#include "app.hpp"

#include <vtr/web_host/https.hpp>

namespace web_app {

using tls_provider = vtr::web_host::tls_provider;
using tls_signer = vtr::web_host::tls_signer;

// The host's server, its frames from the app's frame source.
template <class Listener>
using https_server = vtr::web_host::https_server<Listener, frame_source>;

// The budget is the host's (default_connection_limit over both listeners); the app's
// plaintext builds serve the same number on one.
static_assert(vtr::web_host::default_connection_limit == max_http_connections);
inline constexpr unsigned max_https_connections = vtr::web_host::max_https_connections;
inline constexpr unsigned listener_reserve = vtr::web_host::listener_reserve;

} // namespace web_app
