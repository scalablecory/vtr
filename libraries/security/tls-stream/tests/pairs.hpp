// Both ends of TLS connections over two ends of a stream `Inner`, as the contract suites want
// them: one stream type for the client's end and the server's.
#pragma once

#include "rig.hpp"
#include <list>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace rig {

// A connection that is a client or a server.
struct either {
  client_t* asks = nullptr;
  server_t* serves = nullptr;
  tls::step receive(std::span<std::byte> in, std::span<std::byte> out) noexcept {
    return asks ? asks->receive(in, out) : serves->receive(in, out);
  }
  tls::result<tls::write_step> write(std::span<const std::byte> text,
                                     std::span<std::byte> out) noexcept {
    return asks ? asks->write(text, out) : serves->write(text, out);
  }
  tls::result<std::size_t> close(std::span<std::byte> out) noexcept {
    return asks ? asks->close(out) : serves->close(out);
  }
  tls::result<std::size_t> start(std::span<std::byte> out) noexcept {
    return asks ? asks->start(out) : tls::result<std::size_t>(std::size_t{0});
  }
  bool connected() const noexcept { return asks ? asks->connected() : serves->connected(); }
};

// A connection's two ends. They don't move.
template <class Inner>
struct pair {
  using state_type = tls::stream_state<either, Inner>;
  pair(credentials& k, Inner a, Inner b)
      : ccfg(k.client_config()), scfg(k.server_config()), client(ccfg, cb.storage),
        server(scfg, sb.storage), ce{&client, nullptr}, se{nullptr, &server},
        cs(ce, std::move(a), cb.spans()), ss(se, std::move(b), sb.spans()) {}
  tls::client_config<provider, auth_t> ccfg;
  tls::server_config<provider, signer> scfg;
  buffers cb, sb;
  client_t client;
  server_t server;
  either ce, se;
  state_type cs, ss;

  static task<void> shakes(state_type& s, bool* connected) { *connected = co_await s.handshake(); }
  // Both ends' handshakes; false when one failed.
  task<bool> connects() {
    bool ours = false, theirs = false;
    co_await when_all(shakes(cs, &ours), shakes(ss, &theirs));
    const bool both = ours && theirs;
    co_return both;
  }
};

template <class Inner>
task<void> quiesce_all(std::list<pair<Inner>>& pairs) {
  for (auto& p : pairs) {
    p.cs.close();
    p.ss.close();
    co_await p.cs.quiesce();
    co_await p.ss.quiesce();
  }
}

} // namespace rig
