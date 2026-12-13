// A peer played by hand, for the misbehaviour tests: it runs TLS_AES_128_GCM_SHA256 with
// X25519 from the library's key schedule and record layer (no state machine), so a test
// can send any message, in any order, with any content, encrypted as the real peer would.
// Hosted test code.
#pragma once

#include "harness.hpp"
#include <algorithm>
#include <cstring>
#include <optional>
#include <vector>
#include <vtr/crypto/x25519.hpp>
#include <vtr/tls/handshake.hpp>
#include <vtr/tls/key_schedule.hpp>
#include <vtr/tls/record.hpp>

namespace vtr::tls::testing {

// A handshake message: begin_message, body(writer&), end_message.
template <class F>
bytes message(handshake_type type, F&& body) {
  bytes buf(70000);
  writer w(buf);
  const auto m = begin_message(w, type);
  body(w);
  end_message(w, m);
  REQUIRE(w.ok());
  buf.resize(w.size());
  return buf;
}

// Raw extension bytes (type, length, data) from a writer function.
template <class F>
bytes ext_bytes(F&& f) {
  bytes buf(70000);
  writer w(buf);
  f(w);
  REQUIRE(w.ok());
  buf.resize(w.size());
  return buf;
}
inline bytes raw_ext(std::uint16_t type, const bytes& data) {
  return ext_bytes([&](writer& w) {
    w.u16(type);
    w.vector(2, data, 0, 0xffff);
  });
}

struct rogue {
  using H = crypto::sha256;
  using S = aes_128_gcm_sha256;

  bool is_client;
  crypto::x25519 key;
  transcript<H> t;
  secret<H> c_hs, s_hs, master;
  std::optional<record_protection<S>> send, recv;
  receive_rules rules{.ccs_allowed = true};
  bytes store = bytes(70000);
  handshake_reader reader{store};
  bool hash_reads = true; // read() adds what it reads to the transcript

  explicit rogue(bool client, std::uint8_t seed = 7)
      : is_client(client), key(crypto::x25519::from_private(seed_key(seed))) {}

  static std::array<std::byte, 32> seed_key(std::uint8_t seed) {
    std::array<std::byte, 32> k{};
    for (std::size_t i = 0; i < 32; ++i)
      k[i] = static_cast<std::byte>(seed + i);
    return k;
  }
  std::span<const std::byte> pub() const { return key.public_key(); }

  void hash(const bytes& msg) { t.update(msg); }

  // The handshake secrets from the peer's share (and a PSK), the transcript through the
  // ServerHello; then the handshake keys of both directions.
  void derive(std::span<const std::byte> peer, std::span<const std::byte> psk = {}) {
    auto shared = key.agree(peer);
    REQUIRE(shared.has_value());
    const early_secret<H> es(psk);
    const auto hs = es.handshake(shared->view());
    const auto th = t.current();
    c_hs = hs.client_handshake_traffic_secret(th);
    s_hs = hs.server_handshake_traffic_secret(th);
    master = secret<H>(hs.master().view());
    send.emplace(is_client ? c_hs.view() : s_hs.view());
    recv.emplace(is_client ? s_hs.view() : c_hs.view());
  }
  // Switches both directions to the application keys (transcript through the server's
  // Finished).
  void application_keys(const crypto::digest_of<H>& th) {
    auto c = derive_secret<H>(master.view(), "c ap traffic", th);
    auto s = derive_secret<H>(master.view(), "s ap traffic", th);
    send.emplace(is_client ? c.view() : s.view());
    recv.emplace(is_client ? s.view() : c.view());
  }
  // This side's Finished over the transcript as it stands (`ours` false: the peer's).
  bytes finished(bool ours = true) {
    const auto& base = (is_client == ours) ? c_hs : s_hs;
    const auto fk = finished_key<H>(base.view());
    const auto v = verify_data<H>(fk.view(), t.current());
    return message(handshake_type::finished, [&](writer& w) { w.bytes(v); });
  }

  static bytes plain(content_type type, const bytes& content) {
    bytes out(content.size() + 5);
    auto n = write_plaintext_record(type, content, out);
    REQUIRE(n.has_value());
    out.resize(*n);
    return out;
  }
  // `content` in plaintext records of at most 2^14 bytes each.
  static bytes plain_split(content_type type, const bytes& content) {
    bytes out;
    for (std::size_t at = 0; at < content.size(); at += max_plaintext) {
      const auto end = std::min(content.size(), at + max_plaintext);
      const bytes rec = plain(type, bytes(content.begin() + static_cast<std::ptrdiff_t>(at),
                                          content.begin() + static_cast<std::ptrdiff_t>(end)));
      out.insert(out.end(), rec.begin(), rec.end());
    }
    return out;
  }
  bytes seal(content_type type, const bytes& content) {
    bytes out(content.size() + 64);
    auto n = send->seal(type, content, 0, out);
    REQUIRE(n.has_value());
    out.resize(*n);
    return out;
  }
  // Handshake messages, hashed and sealed together into one record.
  bytes flight(std::initializer_list<bytes> msgs) {
    bytes content;
    for (const auto& m : msgs) {
      hash(m);
      content.insert(content.end(), m.begin(), m.end());
    }
    return seal(content_type::handshake, content);
  }

  // Opens every record of `in` (plaintext before keys); returns the handshake messages
  // read, each hashed. Application data and alerts are appended to `other`.
  std::vector<bytes> read(bytes in, std::vector<std::pair<content_type, bytes>>* other = nullptr) {
    std::vector<bytes> msgs;
    std::size_t at = 0;
    while (at < in.size()) {
      auto f = frame_record(std::span(in).subspan(at));
      REQUIRE(f.has_value());
      REQUIRE(f->size != 0);
      const auto r = std::span(in).subspan(at, f->size);
      at += f->size;
      const bool protected_record = f->header.type == content_type::application_data && recv;
      auto opened = protected_record ? recv->open(r, rules) : open_plaintext(r, rules);
      REQUIRE(opened.has_value());
      if (opened->dropped)
        continue;
      if (opened->type != content_type::handshake) {
        if (other)
          other->emplace_back(opened->type, bytes(opened->content.begin(), opened->content.end()));
        continue;
      }
      REQUIRE(reader.push(opened->content).has_value());
      for (;;) {
        auto m = reader.next();
        REQUIRE(m.has_value());
        if (!*m)
          break;
        msgs.emplace_back((*m)->raw.begin(), (*m)->raw.end());
        if (hash_reads)
          hash(msgs.back());
      }
    }
    return msgs;
  }
};

// A ClientHello by hand: TLS 1.3, AES-128-GCM, X25519 (share `pub`), the given extras.
// `edit` may change any field before it is written.
struct hello_spec {
  std::uint16_t legacy_version = tls12;
  bytes session_id;
  std::vector<std::uint16_t> suites{aes_128_gcm_sha256::code};
  bytes compression{std::byte{0}};
  bool versions = true;
  std::vector<std::uint16_t> version_list{tls13};
  bool groups = true;
  std::vector<std::uint16_t> group_list{group_code::x25519};
  bool shares = true;
  std::vector<key_share_entry> share_list;
  bool sigalgs = true;
  std::vector<std::uint16_t> scheme_list{scheme_code::ecdsa_secp256r1_sha256};
  std::string_view sni;
  std::vector<std::string_view> alpn;
  std::vector<bytes> extra; // raw extensions, appended (pre_shared_key last if any)
};

inline bytes client_hello_message(const hello_spec& h) {
  return message(handshake_type::client_hello, [&](writer& w) {
    w.u16(h.legacy_version);
    const std::byte random[32] = {};
    w.bytes(random);
    w.vector(1, h.session_id, 0, 32);
    const auto cs = w.open(2);
    for (auto c : h.suites)
      w.u16(c);
    w.close(cs, 2, 0xfffe);
    w.vector(1, h.compression, 1, 255);
    const auto e = w.open(2);
    if (!h.sni.empty())
      write_server_name(w, h.sni);
    if (h.groups)
      write_supported_groups(w, h.group_list);
    if (h.shares)
      write_key_share_client(w, h.share_list);
    if (h.versions)
      write_supported_versions_list(w, h.version_list);
    if (h.sigalgs)
      write_signature_algorithms(w, ext::signature_algorithms, h.scheme_list);
    if (!h.alpn.empty())
      write_alpn(w, h.alpn);
    for (const auto& x : h.extra)
      w.bytes(x);
    w.close(e, 0, 0xffff);
  });
}

// A ServerHello by hand, answering a ClientHello's session ID.
struct server_hello_spec {
  std::uint16_t legacy_version = tls12;
  bytes random = bytes(32, std::byte{0x5a});
  std::optional<bytes> session_id; // default: echo
  std::uint16_t suite = aes_128_gcm_sha256::code;
  bool versions = true;
  std::uint16_t version = tls13;
  bool share = true;
  key_share_entry key_share;
  std::vector<bytes> extra;
  bool hrr = false;
  std::uint16_t hrr_group = 0; // 0: no key_share in the HelloRetryRequest
};

inline bytes server_hello_message(const server_hello_spec& h, std::span<const std::byte> echo) {
  return message(handshake_type::server_hello, [&](writer& w) {
    w.u16(h.legacy_version);
    if (h.hrr)
      w.bytes(hello_retry_request_random);
    else
      w.bytes(h.random);
    w.vector(1, h.session_id ? std::span<const std::byte>(*h.session_id) : echo, 0, 32);
    w.u16(h.suite);
    w.u8(0);
    const auto e = w.open(2);
    if (h.hrr && h.hrr_group != 0)
      write_key_share_hrr(w, h.hrr_group);
    if (!h.hrr && h.share)
      write_key_share_server(w, h.key_share);
    if (h.versions)
      write_selected_version(w, h.version);
    for (const auto& x : h.extra)
      w.bytes(x);
    w.close(e, 0, 0xffff);
  });
}

} // namespace vtr::tls::testing
