// A test double for the TLS 1.3 handshake behind vtr/quic/tls.hpp: the same message flow
// at the same encryption levels as TLS (ClientHello and ServerHello at Initial,
// EncryptedExtensions with the transport parameters and the Finished messages at
// Handshake), with secrets derived from the two randoms instead of a key exchange. It
// frames its messages like TLS (type, 24-bit length) so they can be split across CRYPTO
// frames and packets, and it can misbehave on request. Not cryptographically meaningful:
// it exercises QUIC, not TLS.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/protection.hpp>
#include <vtr/quic/tls.hpp>

namespace vtr::quic::testing {

enum : std::uint8_t {
  msg_client_hello = 1,
  msg_server_hello = 2,
  msg_encrypted_extensions = 8,
  msg_finished = 20,
  msg_session_ticket = 4,
};

// How a fake_tls behaves: its side, suite and random, and the misbehaviour it shows.
struct fake_tls_options {
  role side = role::client;
  cipher_suite suite = cipher_suite::aes128_gcm_sha256;
  std::uint8_t seed = 1;
  bool send_tp = true;                  // false: no transport parameters at all
  std::vector<std::byte> tp_override{}; // sent instead of the connection's
  std::uint8_t alert_on_message = 0;    // fail with an alert on receiving this type
  std::uint8_t alert = 40;              // handshake_failure
  bool bad_finished = false;            // the client's Finished does not verify
  std::size_t padding = 0;              // extra bytes in EncryptedExtensions (a big flight)
  std::size_t ticket = 0;               // server: a session ticket of this size at 1-RTT
};

// The handshake double: one side of the message flow above, as a tls_session.
class fake_tls final : public tls_session {
public:
  explicit fake_tls(fake_tls_options options = {}) : o_(std::move(options)) {
    for (std::size_t i = 0; i < 32; ++i)
      random_[i] = static_cast<std::byte>(o_.seed * 31 + i);
  }

  void set_transport_parameters(std::span<const std::byte> tp) noexcept override {
    local_tp_.assign(tp.begin(), tp.end());
  }

  tls_status start(handshake_sink& sink) noexcept override {
    if (o_.side == role::server)
      return tls_status::ok();
    std::vector<std::byte> body(random_.begin(), random_.end());
    append_tp(body);
    client_random_ = random_;
    if (!send(sink, level::initial, msg_client_hello, body))
      return tls_status::fail(alert_internal_error);
    return tls_status::ok();
  }

  tls_status provide(level l, std::span<const std::byte> data,
                     handshake_sink& sink) noexcept override {
    auto& in = in_[static_cast<std::size_t>(l)];
    in.insert(in.end(), data.begin(), data.end());
    provided_[static_cast<std::size_t>(l)] += data.size();
    while (in.size() >= 4) {
      const std::size_t len =
          (std::size_t(in[1]) << 16) | (std::size_t(in[2]) << 8) | std::size_t(in[3]);
      if (in.size() < 4 + len)
        break;
      const auto type = static_cast<std::uint8_t>(in[0]);
      std::vector<std::byte> body(in.begin() + 4,
                                  in.begin() + 4 + static_cast<std::ptrdiff_t>(len));
      in.erase(in.begin(), in.begin() + 4 + static_cast<std::ptrdiff_t>(len));
      if (const auto st = on_message(l, type, body, sink); !st)
        return st;
    }
    return tls_status::ok();
  }

  std::span<const std::byte> peer_transport_parameters() const noexcept override {
    return peer_tp_;
  }
  bool complete() const noexcept override { return complete_; }

  // What the double gave the connection, for tests that build packets themselves.
  std::span<const std::byte> secret(level l, bool write) const noexcept {
    const auto& s = secrets_[static_cast<std::size_t>(l)][write ? 1 : 0];
    return std::span(s.data(), secret_size(o_.suite));
  }
  std::size_t provided(level l) const noexcept { return provided_[static_cast<std::size_t>(l)]; }
  std::size_t messages() const noexcept { return messages_; }

private:
  void append_tp(std::vector<std::byte>& body) const {
    if (!o_.send_tp) {
      body.push_back(std::byte{0});
      body.push_back(std::byte{0});
      return;
    }
    const auto& tp = o_.tp_override.empty() ? local_tp_ : o_.tp_override;
    body.push_back(static_cast<std::byte>(tp.size() >> 8));
    body.push_back(static_cast<std::byte>(tp.size()));
    body.insert(body.end(), tp.begin(), tp.end());
  }
  bool read_tp(std::span<const std::byte> b) {
    if (b.size() < 2)
      return false;
    const std::size_t n = (std::size_t(b[0]) << 8) | std::size_t(b[1]);
    if (b.size() < 2 + n)
      return false;
    if (n == 0)
      return true; // none sent: the connection notices at completion
    peer_tp_.assign(b.begin() + 2, b.begin() + 2 + static_cast<std::ptrdiff_t>(n));
    return true;
  }
  bool send(handshake_sink& sink, level l, std::uint8_t type, std::span<const std::byte> body) {
    std::vector<std::byte> m{
        static_cast<std::byte>(type), static_cast<std::byte>(body.size() >> 16),
        static_cast<std::byte>(body.size() >> 8), static_cast<std::byte>(body.size())};
    m.insert(m.end(), body.begin(), body.end());
    return sink.write_handshake(l, m);
  }
  // Both sides derive the same secrets from the two randoms.
  void derive(const char* label, std::array<std::byte, 48>& out) const {
    vtr::crypto::hmac<vtr::crypto::sha384> m{std::span<const std::byte>(client_random_)};
    m.update(std::span(reinterpret_cast<const std::byte*>(label),
                       std::char_traits<char>::length(label)));
    m.update(server_random_);
    const auto d = m.finish();
    std::copy(d.begin(), d.end(), out.begin());
  }
  bool install(handshake_sink& sink, level l, const char* client_label, const char* server_label) {
    auto& s = secrets_[static_cast<std::size_t>(l)];
    std::array<std::byte, 48> c{}, sv{};
    derive(client_label, c);
    derive(server_label, sv);
    const bool client = o_.side == role::client;
    s[1] = client ? c : sv; // write
    s[0] = client ? sv : c; // read
    const std::size_t n = secret_size(o_.suite);
    return sink.set_write_secret(l, o_.suite, std::span(s[1].data(), n)) &&
           sink.set_read_secret(l, o_.suite, std::span(s[0].data(), n));
  }
  std::array<std::byte, 32> finished(const char* who) const {
    std::array<std::byte, 48> d{};
    derive(who, d);
    std::array<std::byte, 32> f{};
    std::copy_n(d.begin(), 32, f.begin());
    return f;
  }

  tls_status on_message(level l, std::uint8_t type, std::span<const std::byte> body,
                        handshake_sink& sink) {
    ++messages_;
    if (o_.alert_on_message == type)
      return tls_status::fail(o_.alert);
    const bool server = o_.side == role::server;
    if (server && l == level::initial && type == msg_client_hello) {
      if (body.size() < 32 || !read_tp(body.subspan(32)))
        return tls_status::fail(50); // decode_error
      std::copy_n(body.begin(), 32, client_random_.begin());
      server_random_ = random_;
      if (!send(sink, level::initial, msg_server_hello, server_random_) ||
          !install(sink, level::handshake, "c hs", "s hs"))
        return tls_status::fail(alert_internal_error);
      std::vector<std::byte> ee;
      append_tp(ee);
      ee.resize(ee.size() + o_.padding, std::byte{0x5a});
      const auto fin = finished("s fin");
      if (!send(sink, level::handshake, msg_encrypted_extensions, ee) ||
          !send(sink, level::handshake, msg_finished, fin) ||
          !install(sink, level::application, "c ap", "s ap"))
        return tls_status::fail(alert_internal_error);
      return tls_status::ok();
    }
    if (!server && l == level::initial && type == msg_server_hello) {
      if (body.size() != 32)
        return tls_status::fail(50);
      std::copy_n(body.begin(), 32, server_random_.begin());
      if (!install(sink, level::handshake, "c hs", "s hs"))
        return tls_status::fail(alert_internal_error);
      return tls_status::ok();
    }
    if (!server && l == level::handshake && type == msg_encrypted_extensions) {
      if (!read_tp(body))
        return tls_status::fail(50);
      return tls_status::ok();
    }
    if (!server && l == level::handshake && type == msg_finished) {
      const auto want = finished("s fin");
      if (body.size() != 32 || !std::equal(body.begin(), body.end(), want.begin()))
        return tls_status::fail(51); // decrypt_error
      auto fin = finished("c fin");
      if (o_.bad_finished)
        fin[0] ^= std::byte{1};
      if (!send(sink, level::handshake, msg_finished, fin) ||
          !install(sink, level::application, "c ap", "s ap"))
        return tls_status::fail(alert_internal_error);
      complete_ = true;
      return tls_status::ok();
    }
    if (server && l == level::handshake && type == msg_finished) {
      const auto want = finished("c fin");
      if (body.size() != 32 || !std::equal(body.begin(), body.end(), want.begin()))
        return tls_status::fail(51);
      complete_ = true;
      if (o_.ticket) {
        std::vector<std::byte> t(o_.ticket, std::byte{0x77});
        if (!send(sink, level::application, msg_session_ticket, t))
          return tls_status::fail(alert_internal_error);
      }
      return tls_status::ok();
    }
    if (l == level::application && type == msg_session_ticket && !server)
      return tls_status::ok();
    return tls_status::fail(alert_unexpected_message);
  }

  fake_tls_options o_;
  std::array<std::byte, 32> random_{}, client_random_{}, server_random_{};
  std::vector<std::byte> local_tp_, peer_tp_;
  std::array<std::vector<std::byte>, 3> in_;
  std::array<std::size_t, 3> provided_{};
  std::array<std::array<std::array<std::byte, 48>, 2>, 3> secrets_{};
  std::size_t messages_ = 0;
  bool complete_ = false;
};

// A client whose ClientHello is RFC 9001 A.2's, byte for byte; it does nothing more.
class scripted_client final : public tls_session {
public:
  explicit scripted_client(std::vector<std::byte> hello) : hello_(std::move(hello)) {}
  void set_transport_parameters(std::span<const std::byte>) noexcept override {}
  tls_status start(handshake_sink& sink) noexcept override {
    return sink.write_handshake(level::initial, hello_) ? tls_status::ok()
                                                        : tls_status::fail(alert_internal_error);
  }
  tls_status provide(level l, std::span<const std::byte> data, handshake_sink&) noexcept override {
    received_[static_cast<std::size_t>(l)].insert(received_[static_cast<std::size_t>(l)].end(),
                                                  data.begin(), data.end());
    return tls_status::ok();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override { return {}; }
  bool complete() const noexcept override { return false; }
  std::array<std::vector<std::byte>, 3> received_;

private:
  std::vector<std::byte> hello_;
};

// A server that only collects what it receives (for the A.2 packet arriving at a server).
class collecting_server final : public tls_session {
public:
  void set_transport_parameters(std::span<const std::byte>) noexcept override {}
  tls_status start(handshake_sink&) noexcept override { return tls_status::ok(); }
  tls_status provide(level l, std::span<const std::byte> data, handshake_sink&) noexcept override {
    received[static_cast<std::size_t>(l)].insert(received[static_cast<std::size_t>(l)].end(),
                                                 data.begin(), data.end());
    return tls_status::ok();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override { return {}; }
  bool complete() const noexcept override { return false; }
  std::array<std::vector<std::byte>, 3> received;
};

} // namespace vtr::quic::testing
