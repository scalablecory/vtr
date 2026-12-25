// Bounded Linux M1 handshake diagnostics. The process output is retained on test failure;
// no packet bytes, key material or successful-handshake work is recorded here.
#pragma once

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/log/linux.hpp>

namespace web_app {

// Selected only by linux_sockets.cpp's TLS server. The first eight reasons precede
// connection cleanup; later failures remain counted by the server's existing counters.
struct host_https_reports {
  vtr::log::linux_stderr::fd_out output = vtr::log::linux_stderr::fd_out::never_blocking();
  unsigned emitted = 0;
  // A handshake's operation (reports.hpp's handshake_started): none, so the server's frame
  // holds an empty token.
  struct no_operation {};
  template <class... Args>
  static no_operation handshake_started(const Args&...) noexcept {
    return {};
  }
  template <class... Args>
  void handshake(const Args&...) const noexcept {}
  template <class... Args>
  void handshake_failed(const Args&...) const noexcept {}

  void handshake_error(vtr::errc code, bool stopping, bool has_alert, unsigned char alert,
                       bool from_peer) noexcept {
    if (emitted == 8 || output.blocks())
      return;
    ++emitted;
    char line[192];
    const int size = std::snprintf(
        line, sizeof line,
        "https handshake error %u: code=%s stopping=%u has_alert=%u alert=%u peer=%u\n", emitted,
        vtr::errc_name(code), unsigned{stopping}, unsigned{has_alert}, unsigned{alert},
        unsigned{from_peer});
    if (size > 0 && static_cast<unsigned>(size) < sizeof line)
      output.write({line, static_cast<unsigned>(size)});
  }
};

} // namespace web_app
