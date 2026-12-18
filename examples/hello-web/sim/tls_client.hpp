// The client side the hello-web twins share for HTTP and HTTPS (twin_https.cpp,
// events_twin_test.cpp): a GET with Connection: close read to the server's close, over
// plain TCP on port 80 or over TLS on port 443 (HTTP/1.1, no ALPN unless the test sets
// one), and the TLS client's state, its authenticator and clock the test's choice. Host 2
// is the application, as in every hello-web twin.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>

namespace hello_tls {

using namespace vtr;
using net::testing::addr;

// What the client saw: the status code (0: no response), the head, the body, and for
// HTTPS whether the handshake completed and the protocol ALPN chose.
struct reply {
  int code = 0;
  std::string head;
  std::string body;
  bool handshake = false;
  std::string alpn;
};

// The response's status, head and body from its whole text.
inline void parse_reply(const std::string& text, reply* out) {
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->head = text.substr(0, blank == std::string::npos ? text.size() : blank + 2);
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// `path` as a request with Connection: close in a buffer of `pool`.
inline vtr::lease request_of(buffer_pool& pool, const std::string& path) {
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  return req;
}

// Reads `s` to its end into `text`.
template <class Stream>
task<void> read_all(Stream& s, buffer_pool& pool, std::string* text) {
  for (;;) {
    auto c = co_await s.read(pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      co_return;
    const auto b = c.buffer.bytes();
    text->append(reinterpret_cast<const char*>(b.data()), b.size());
  }
}

// GET `path` over plain HTTP on port 80.
inline task<void> get(net::stack& client, buffer_pool& pool, std::string path, reply* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  if (!(co_await io::write_all(*s, request_of(pool, path), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  co_await read_all(*s, pool, &text);
  parse_reply(text, out);
}

using provider = tls::default_provider;

// The client's TLS: a DRBG from a fixed seed, `Clock` over the executor (a struct of one
// executor pointer), `Authenticator` as given, `vtr.local` asked, no ALPN unless a test
// sets one; and one connection's TLS memory. Neither copied nor moved: cfg points at the
// members.
template <class Authenticator, class Clock>
struct client_tls {
  client_tls(exec::executor& ex, Authenticator authenticate)
      : entropy(0x636c74), clock{&ex}, auth(std::move(authenticate)) {}
  client_tls(const client_tls&) = delete;
  client_tls& operator=(const client_tls&) = delete;
  using connection = tls::client<provider, Authenticator>;

  random::seeded_source entropy;
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  Clock clock;
  Authenticator auth;
  tls::client_config<provider, Authenticator> cfg{.random = drbg,
                                                  .clock = tls::clock_ref(clock),
                                                  .authenticator = auth,
                                                  .server_name = "vtr.local"};
  std::array<std::byte, tls::max_record> in{};
  std::array<std::byte, 8192> out{};
  std::array<std::byte, 4096> plain{};
  std::array<std::byte, 8192> storage{}; // the server's Certificate, reassembled
};

// A TCP connection to `to`, over IPv4 or IPv6, and the stream TLS runs over.
inline auto connect_to(net::stack& client, io::ipv4_endpoint to) {
  return net::legacy::tcp_connect(client, to, {});
}
inline auto connect_to(net::stack& client, io::ipv6_endpoint to) {
  return net::legacy::tcp6_connect(client, to, {});
}
template <class Endpoint>
using stream_to = std::conditional_t<std::is_same_v<Endpoint, io::ipv6_endpoint>, net::tcp6_stream,
                                     net::tcp_stream>;

// The handshake, a failure counted as not completed.
template <class State>
task<bool> handshake(State& state) {
  bool shaken = false;
  try {
    shaken = co_await state.handshake({});
  } catch (const vtr::failure&) {
    shaken = false;
  }
  co_return shaken;
}

// GET `path` over HTTPS on `to` as HTTP/1.1: the handshake, the request, the response read
// to the server's close.
template <class Tls, class Endpoint>
task<void> get_secure(net::stack& client, buffer_pool& pool, Tls& tls_side, Endpoint to,
                      std::string path, reply* out) {
  auto s = co_await connect_to(client, to);
  if (!s)
    co_return;
  using conn_type = typename Tls::connection;
  conn_type conn(tls_side.cfg, tls_side.storage);
  tls::stream_state<conn_type, stream_to<Endpoint>> state(
      conn, std::move(*s),
      tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
  out->handshake = co_await handshake(state);
  out->alpn = std::string(conn.alpn());
  if (out->handshake) {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    auto sent =
        co_await hs.write(request_of(pool, path), io::cancel_token{}, io::write_option::flush);
    if (sent.status) {
      std::string text;
      co_await read_all(hs, pool, &text);
      parse_reply(text, out);
    }
  }
  state.close();
  co_await state.quiesce();
}

} // namespace hello_tls
