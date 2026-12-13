// In-memory harness for the TLS state machines: a fixed clock, a seeded DRBG, the test
// certificates (tests/vectors/certs.txt, from tools/crypto-vectors/tls_certs.py), and a
// pump that carries records between two endpoints and logs their events. Hosted test
// code: it allocates freely.
#pragma once

#include "vectors.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/x509/certificate.hpp>

namespace vtr::tls::testing {

using bytes = std::vector<std::byte>;

// 2026-06-01T00:00:00Z: every test certificate is valid then, but the expired one.
inline constexpr std::uint64_t test_time_ms = 1780272000000ull;

struct fixed_clock {
  std::uint64_t ms = test_time_ms;
  std::uint64_t unix_ms() const { return ms; }
};

inline const std::map<std::string, bytes>& certs() {
  static const std::map<std::string, bytes> m = [] {
    std::map<std::string, bytes> out;
    for (const auto& s : read_steps("certs.txt"))
      for (const auto& [k, v] : s.fields)
        out[k] = hex(v);
    return out;
  }();
  return m;
}
inline std::span<const std::byte> cert(const std::string& name) {
  const auto i = certs().find(name);
  return i == certs().end() ? std::span<const std::byte>{} : std::span<const std::byte>(i->second);
}

// An HMAC-DRBG over a seeded source; not movable (the DRBG refers to the source).
struct seeded_drbg {
  explicit seeded_drbg(std::uint64_t seed) : source(seed), drbg(make(source)) {}
  seeded_drbg(const seeded_drbg&) = delete;
  bool generate(std::span<std::byte> out) { return drbg.generate(out); }
  random::seeded_source source;
  crypto::hmac_drbg drbg;

private:
  static crypto::hmac_drbg make(random::seeded_source& s) {
    return std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s)}));
  }
};

// Trust anchors parsed from certs.txt.
struct anchors {
  std::vector<x509::certificate> list;
  explicit anchors(std::initializer_list<const char*> names) {
    for (const char* n : names)
      list.push_back(*x509::parse_trust_anchor(cert(n)));
  }
};

struct log_entry {
  event what;
  alert error;
  bool from_peer;
};

// One side of a pump: what it received and its events.
struct side {
  bytes inbox;
  bytes app;
  bytes last_ticket;          // the bytes of the last event::ticket
  std::vector<bytes> tickets; // of every event::ticket
  std::vector<log_entry> events;
  bool failed = false;
  alert error = alert::close_notify;
  bool from_peer = false;
  bool done = false;
  std::size_t steps = 0;
  bool saw(event e) const {
    for (const auto& l : events)
      if (l.what == e)
        return true;
    return false;
  }
};

inline constexpr std::size_t out_size = 2 * max_record + 4096;

// Feeds `s.inbox` to `e` until it needs more input or fails; what it writes goes to
// `peer`. `on_event` sees each step with an event. Bounded, so a spin fails the test.
// `room`: the output each step may fill.
template <class E, class F>
void feed(E& e, side& s, bytes& peer, F&& on_event, std::size_t room = out_size) {
  bytes out(room);
  for (int guard = 0; guard < 100000; ++guard) {
    auto st = e.receive(s.inbox, out);
    ++s.steps;
    peer.insert(peer.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(st.written));
    if (st.what != event::none) {
      s.events.push_back({st.what, st.error, st.from_peer});
      if (st.what == event::data)
        s.app.insert(s.app.end(), st.data.begin(), st.data.end());
      if (st.what == event::ticket) {
        s.last_ticket.assign(st.data.begin(), st.data.end());
        s.tickets.push_back(s.last_ticket);
      }
      if (st.what == event::handshake_done)
        s.done = true;
      on_event(st);
    }
    if (st.what == event::failed) {
      s.failed = true;
      s.error = st.error;
      s.from_peer = st.from_peer;
      return;
    }
    s.inbox.erase(s.inbox.begin(), s.inbox.begin() + static_cast<std::ptrdiff_t>(st.consumed));
    if (st.consumed == 0 && st.written == 0 && st.what == event::none)
      return;
  }
  s.failed = true; // the guard: a spin
}
template <class E>
void feed(E& e, side& s, bytes& peer) {
  feed(e, s, peer, [](const tls::step&) {});
}

// Feeds `records` to an endpoint and returns what it wrote. All of it is consumed unless
// the endpoint failed.
template <class E>
bytes deliver(E& e, side& s, const bytes& records, std::size_t room = out_size) {
  s.inbox = records;
  bytes out;
  feed(e, s, out, [](const tls::step&) {}, room);
  CHECK(s.inbox.empty() || s.failed);
  return out;
}

// Runs a client and a server until both are quiet. `tamper` may change the bytes in
// flight to the client (true) or the server (false) before each delivery.
template <class C, class S, class T>
void pump(C& c, side& cs, S& s, side& ss, T&& tamper) {
  for (int round = 0; round < 64; ++round) {
    const bool c_had = !cs.inbox.empty(), s_had = !ss.inbox.empty();
    if (!ss.inbox.empty() && !ss.failed) {
      tamper(false, ss.inbox);
      feed(s, ss, cs.inbox);
    }
    if (!cs.inbox.empty() && !cs.failed) {
      tamper(true, cs.inbox);
      feed(c, cs, ss.inbox);
    }
    if (!c_had && !s_had)
      return;
    if (cs.failed && ss.failed)
      return;
    // A failed side still delivers its alert to the other; then stop.
    if ((cs.failed || ss.failed) && round > 0) {
      if (!cs.failed && !cs.inbox.empty())
        feed(c, cs, ss.inbox);
      if (!ss.failed && !ss.inbox.empty())
        feed(s, ss, cs.inbox);
      return;
    }
  }
}
template <class C, class S>
void pump(C& c, side& cs, S& s, side& ss) {
  pump(c, cs, s, ss, [](bool, bytes&) {});
}

inline std::span<const std::byte> as_bytes(std::string_view s) {
  return std::as_bytes(std::span(s.data(), s.size()));
}

} // namespace vtr::tls::testing
