// The setting of the state-machine fuzz target, shared with the test that makes and checks
// its seeds (tests/fuzz_seed_test.cpp). Hosted fuzzing code.
//
// A fuzzed endpoint (the client or the server, by the input's first byte) is built
// deterministically: fixed DRBG seeds, a fixed clock, and a null AEAD in place of
// AES-GCM (a record is its plaintext and a 16-byte tag that is not checked), so a mutated
// record decrypts to the mutation and the fuzzer reaches the parsers and checks behind the
// record layer: EncryptedExtensions, Certificate (x509), CertificateVerify, Finished,
// NewSessionTicket, KeyUpdate and alerts. The rest of the input is what the peer sends.
// Because the endpoint is deterministic, a conversation recorded in the same setting
// replays to its end: those recordings are the seeds.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/x509/certificate.hpp>

namespace vtr::tls::fuzzing {

using bytes = std::vector<std::byte>;

// Seals as the plaintext and a zero tag; opens anything at least a tag long.
struct null_aead {
  static constexpr std::size_t key_size = 16;
  static constexpr std::size_t tag_size = 16;
  static constexpr std::uint64_t max_message = std::uint64_t{1} << 36;
  bool seal(std::span<const std::byte, 12>, std::span<const std::byte>,
            std::span<const std::byte> in, std::span<std::byte> out) const noexcept {
    if (out.size() < in.size() + tag_size)
      return false;
    if (!in.empty())
      std::memmove(out.data(), in.data(), in.size());
    std::memset(out.data() + in.size(), 0, tag_size);
    return true;
  }
  bool open(std::span<const std::byte, 12>, std::span<const std::byte>,
            std::span<const std::byte> in, std::span<std::byte> out) const noexcept {
    if (in.size() < tag_size || out.size() < in.size() - tag_size)
      return false;
    if (in.size() > tag_size)
      std::memmove(out.data(), in.data(), in.size() - tag_size);
    return true;
  }
};

// TLS_AES_128_GCM_SHA256's code and hash with the null AEAD; a key is due for an update
// after 8 records, so the automatic KeyUpdate is reached too.
struct null_suite {
  static constexpr std::uint16_t code = 0x1301;
  using hash = crypto::sha256;
  using aead = null_aead;
  static constexpr std::uint64_t max_records = 16;
  static aead make(std::span<const std::byte, 16>, crypto::cpu_features) noexcept { return {}; }
};

using client_provider =
    provider<suite_list<null_suite>, group_list<x25519, secp256r1>, default_schemes>;
using server_provider = client_provider;
// Only P-256, which the client does not share first: a HelloRetryRequest.
using server_retry_provider =
    provider<suite_list<null_suite>, group_list<secp256r1>, default_schemes>;

// Takes the leaf's key without validating the chain (x509 has its own fuzz target).
struct any_key {
  static constexpr std::size_t max_chain = 4;
  result<x509::public_key_view> authenticate(certificate_chain chain, std::string_view,
                                             std::int64_t) noexcept {
    auto c = x509::parse(chain[0]);
    if (!c)
      return std::unexpected(alert::bad_certificate);
    return c->key;
  }
};

struct fixed_clock {
  std::uint64_t ms = 1780272000000ull;
  std::uint64_t unix_ms() const noexcept { return ms; }
};

struct drbg {
  explicit drbg(std::uint64_t seed) : source(seed), d(make(source)) {}
  drbg(const drbg&) = delete;
  random::seeded_source source;
  crypto::hmac_drbg d;

private:
  static crypto::hmac_drbg make(random::seeded_source& s) {
    return std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s)}));
  }
};

// The server's certificate (tests/vectors/certs.txt, leaf_p256: server.test) and its key.
inline constexpr std::string_view leaf_hex =
    "308201d330820178a0030201020214708aefd1c9e52d770d02aee8adcf0c3878ff6b63300a06082a8648ce3d040302"
    "30"
    "183116301406035504030c0d767472207465737420726f6f74301e170d3236303130313030303030305a170d323730"
    "31"
    "30313030303030305a30163114301206035504030c0b7365727665722e746573743059301306072a8648ce3d020106"
    "08"
    "2a8648ce3d03010703420004833eff8d549a09d9ad9d8606a5b452e772189ce16b8d508f9cdbfff9d5b78566e82166"
    "a0"
    "0482e232b17240f728522d304d4b207d5b9e0728dd5726cb40a265bda381a130819e301d0603551d0e0416041461d8"
    "12"
    "0d407cd453bfa696e91c8e020bb47c132c301f0603551d230418301680148878435501ac8fa7eef82b765081d2d27b"
    "4d"
    "a130300c0603551d130101ff04023000300e0603551d0f0101ff04040302078030130603551d25040c300a06082b06"
    "01"
    "050507030130290603551d1104223020820b7365727665722e74657374820b2a2e77696c642e7465737487047f0000"
    "01"
    "300a06082a8648ce3d0403020349003046022100c84b22cc251802a5b1229be4647ff7070a0d2d67a9f48076c738cd"
    "88"
    "0cae8f31022100d18f52e4491809d81f44713e84e03821690906e6221e63dcd3a449bcca602512";

inline bytes unhex(std::string_view h) {
  bytes out(h.size() / 2);
  auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(nib(h[2 * i]) * 16 + nib(h[2 * i + 1]));
  return out;
}

using p256_signer = crypto::ecdsa_p256_sha256::signer;
inline p256_signer server_key() {
  std::array<std::byte, 32> k{};
  k[30] = std::byte{0x20};
  k[31] = std::byte{0x02};
  return *p256_signer::from_private(k);
}

// The input's first byte.
enum mode : std::uint8_t {
  fuzz_client = 1, // else the server
  retry = 2,       // the server prefers P-256: a HelloRetryRequest
  resume = 4,      // a first connection's ticket is offered
};
inline constexpr std::uint8_t mode_count = 8;

inline constexpr std::size_t out_size = 2 * max_record + 4096;

// What feeding an endpoint reached.
struct reached {
  bool connected = false;
  bool resumed = false;
  bool peer_closed = false;
  bool failed = false;
  std::size_t data = 0;
  std::size_t tickets = 0;
  bytes last_ticket;
};

// Feeds `in` to `e` until it needs more or fails; what it writes is appended to `to_peer`.
template <class E>
void feed(E& e, std::span<std::byte> in, bytes& to_peer, reached& r) {
  static bytes out(out_size);
  for (int guard = 0; guard < 4096; ++guard) {
    const step st = e.receive(in, out);
    to_peer.insert(to_peer.end(), out.begin(),
                   out.begin() + static_cast<std::ptrdiff_t>(st.written));
    switch (st.what) {
    case event::failed:
      r.failed = true;
      return;
    case event::handshake_done:
      r.connected = true;
      r.resumed = e.resumed();
      break;
    case event::data:
      r.data += st.data.size();
      break;
    case event::ticket:
      ++r.tickets;
      r.last_ticket.assign(st.data.begin(), st.data.end());
      break;
    case event::peer_closed:
      r.peer_closed = true;
      break;
    default:
      break;
    }
    in = in.subspan(st.consumed);
    if (st.consumed == 0 && st.written == 0 && st.what == event::none)
      return;
  }
  __builtin_trap(); // a spin: an endpoint that neither consumes nor reports
}

// Appends a write's records (or nothing when the endpoint refuses) to `to_peer`.
template <class E>
void say(E& e, std::string_view text, bytes& to_peer) {
  static bytes out(out_size);
  auto w = e.write(std::as_bytes(std::span(text.data(), text.size())), out);
  if (w)
    to_peer.insert(to_peer.end(), out.begin(),
                   out.begin() + static_cast<std::ptrdiff_t>(w->written));
}
template <class R>
void append(R r, const bytes& out, bytes& to_peer) {
  if (r)
    to_peer.insert(to_peer.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*r));
}

template <class SP>
struct world {
  fixed_clock clk;
  drbg crng{11}, srng{12};
  any_key auth;
  p256_signer key = server_key();
  bytes der = unhex(leaf_hex);
  std::array<std::span<const std::byte>, 1> chain{std::span<const std::byte>(der)};
  ticket_keys<> tickets;
  std::array<std::string_view, 2> alpn{"h2", "http/1.1"};
  std::array<std::string_view, 1> names{"server.test"};
  bytes cstore = bytes(16384), sstore = bytes(4096);
  session kept;
  bytes kept_ticket;
  std::optional<client<client_provider, any_key>> c;
  std::optional<server<SP, p256_signer>> s;

  world() { (void)tickets.rotate(srng.d); }

  void make(bool offer_session) {
    const client_config<client_provider, any_key> cc{.random = crng.d,
                                                     .clock = clock_ref(clk),
                                                     .authenticator = auth,
                                                     .server_name = "server.test",
                                                     .alpn = alpn,
                                                     .resume = offer_session ? &kept : nullptr};
    const server_config<SP, p256_signer> sc{.random = srng.d,
                                            .clock = clock_ref(clk),
                                            .certificates = chain,
                                            .key = key,
                                            .alpn = alpn,
                                            .server_names = names,
                                            .tickets = ticket_ref(tickets),
                                            .tickets_per_handshake = 2};
    c.emplace(cc, cstore);
    s.emplace(sc, sstore);
  }

  // One whole conversation: the handshake, data, KeyUpdate (asked and due), close_notify
  // both ways. `to_client` and `to_server` collect what each side received.
  void converse(bytes& to_client, bytes& to_server) {
    bytes out(out_size), cin, sin;
    reached rc, rs;
    append(c->start(out), out, sin);
    auto pump = [&] {
      for (int round = 0; round < 16 && (!cin.empty() || !sin.empty()); ++round) {
        bytes a;
        a.swap(sin);
        to_server.insert(to_server.end(), a.begin(), a.end());
        feed(*s, a, cin, rs);
        bytes b;
        b.swap(cin);
        to_client.insert(to_client.end(), b.begin(), b.end());
        feed(*c, b, sin, rc);
      }
    };
    pump();
    say(*c, "hello", sin);
    append(c->update_key(true, out), out, sin);
    say(*s, "world", cin);
    append(s->update_key(false, out), out, cin);
    pump();
    for (int i = 0; i < 10; ++i) { // past the null suite's key_update_due()
      say(*c, "c", sin);
      say(*s, "s", cin);
    }
    pump();
    append(s->close(out), out, cin);
    append(c->close(out), out, sin);
    pump();
    if (rc.tickets != 0) {
      kept = c->ticket().clone();
      kept_ticket = rc.last_ticket;
      kept.ticket = kept_ticket;
    }
  }

  // A first connection whose ticket the next one offers.
  void prepare_resume() {
    make(false);
    bytes a, b;
    converse(a, b);
    clk.ms += 1000;
    make(true);
  }
};

// The conversation a mode's seed records: what the fuzzed side received.
template <class SP>
bytes conversation(std::uint8_t m) {
  world<SP> w;
  if (m & resume)
    w.prepare_resume();
  else
    w.make(false);
  bytes to_client, to_server;
  w.converse(to_client, to_server);
  bytes seed{std::byte{m}};
  const bytes& in = (m & fuzz_client) ? to_client : to_server;
  seed.insert(seed.end(), in.begin(), in.end());
  return seed;
}
inline bytes seed_for(std::uint8_t m) {
  return (m & retry) ? conversation<server_retry_provider>(m) : conversation<server_provider>(m);
}

// One fuzz input: the mode byte, then what the peer sends.
template <class SP>
reached run(std::uint8_t m, std::span<std::byte> in) {
  world<SP> w;
  if (m & resume)
    w.prepare_resume();
  else
    w.make(false);
  bytes out(out_size), sink;
  reached r;
  if (m & fuzz_client) {
    append(w.c->start(out), out, sink);
    feed(*w.c, in, sink, r);
    if (r.connected && !r.failed) { // the output paths after the handshake
      say(*w.c, "after", sink);
      append(w.c->update_key(true, out), out, sink);
      append(w.c->close(out), out, sink);
    }
  } else {
    feed(*w.s, in, sink, r);
    if (r.connected && !r.failed) {
      say(*w.s, "after", sink);
      append(w.s->update_key(false, out), out, sink);
      append(w.s->close(out), out, sink);
    }
  }
  return r;
}
inline reached one_input(const std::uint8_t* data, std::size_t size) {
  static bytes in;
  if (size == 0)
    return {};
  const auto m = static_cast<std::uint8_t>(data[0] % mode_count);
  in.assign(reinterpret_cast<const std::byte*>(data) + 1,
            reinterpret_cast<const std::byte*>(data) + size);
  return (m & retry) ? run<server_retry_provider>(m, in) : run<server_provider>(m, in);
}

} // namespace vtr::tls::fuzzing
