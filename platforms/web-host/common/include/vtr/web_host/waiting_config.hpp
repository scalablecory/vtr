// The HTTP server's settings on a host whose connections wait for their buffers
// (web::buffer_waits, decision 0123). With sources a response's `write_timeout` also covers
// its wait for a buffer and the body its handler pulls (http/sources.hpp), so one no longer
// than `body_timeout` closes a stalled upload in silence where the client is owed a 408.
#pragma once

#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/http/server_config.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// The settings HTTP/1.1 waits under, and what HTTP/2 beside it, which has no sources, keeps
// of the host's own. Outlives every connection, as any http::server_config.
class waiting_config : public http::server_config {
public:
  // From settings the application did not choose: a response gets the time it had, after
  // the time its body may take.
  static waiting_config derived_from(const http::server_config& host) noexcept {
    waiting_config out(host);
    out.write_timeout = host.body_timeout + host.write_timeout;
    return out;
  }
  // The application's own settings, unchanged; panics when its write_timeout leaves a
  // stalled upload no time for its 408.
  static waiting_config checked(const http::server_config& own) noexcept {
    if (own.write_timeout <= own.body_timeout)
      vtr::panic("web::buffer_waits: write_timeout must be longer than body_timeout");
    return waiting_config(own);
  }
  // The settings before the derivation: HTTP/2's.
  [[nodiscard]] http::server_config http2() const noexcept {
    http::server_config out = *this;
    out.write_timeout = http2_write_timeout_;
    return out;
  }

private:
  explicit waiting_config(const http::server_config& from) noexcept
      : http::server_config(from), http2_write_timeout_(from.write_timeout) {}
  time::duration http2_write_timeout_; // write_timeout as the host or application set it
};

// The settings' type for `Waits` (web_host::buffer_waits_of), and the host's default ones:
// http's own type without the option.
template <class Waits>
using server_config_for =
    std::conditional_t<std::is_void_v<Waits>, http::server_config, waiting_config>;
// Returned by auto: named, waiting_config would be in the symbol of a program without it,
// which the footprint gates refuse.
template <class Waits>
auto settings_for(const http::server_config& host) noexcept {
  if constexpr (std::is_void_v<Waits>)
    return host;
  else
    return waiting_config::derived_from(host);
}

} // namespace vtr::web_host
