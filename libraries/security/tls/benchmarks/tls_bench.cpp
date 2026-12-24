// Seal and open of a full 16 KiB record with each suite (AES on the portable path, the
// default cpu_features, and with the CPU's instructions), and one side of a handshake, full
// and resumed.
#include "../examples/credentials.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls/server.hpp>
#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#elif defined(__x86_64__)
#include <cpuid.h>
#endif

using namespace vtr;
using namespace vtr::tls;

namespace {

std::byte record_buf[max_record + 64];
std::byte opened_buf[max_record + 64];

template <class S>
std::array<std::byte, S::hash::digest_size> secret_for() {
  std::array<std::byte, S::hash::digest_size> s{};
  for (std::size_t i = 0; i < s.size(); ++i)
    s[i] = static_cast<std::byte>(i);
  return s;
}

// The smoke run (ctest, debug builds, portable AES) does a few records of the measured
// size instead of 1000: the record size stays 16 KiB, only the count shrinks.
std::uint64_t smoke_iterations(std::uint64_t n) {
  return bench::size<std::uint64_t>(n < 4 ? n : 4, n);
}

crypto::cpu_features host_aes() {
#if defined(__x86_64__)
  // CPUID itself: __builtin_cpu_supports needs the compiler's runtime library, which a
  // Windows program does not link.
  unsigned a = 0, b = 0, c = 0, d = 0;
  const bool leaf = __get_cpuid(1, &a, &b, &c, &d) != 0, aes = leaf && (c & bit_AES) != 0,
             clmul = leaf && (c & bit_PCLMUL) != 0 && (c & bit_SSSE3) != 0;
#elif defined(__aarch64__) && defined(__linux__)
  const unsigned long hw = getauxval(AT_HWCAP);
  const bool aes = (hw & (1ul << 3)) != 0, clmul = (hw & (1ul << 4)) != 0; // AES, PMULL
#else
  const bool aes = false, clmul = false;
#endif
  return {.aes = aes, .clmul = clmul};
}

template <class S>
void seal_loop(std::uint64_t n, crypto::cpu_features cpu = {}) {
  const auto sec = secret_for<S>();
  record_protection<S> tx(sec, cpu);
  n = smoke_iterations(n);
  for (std::uint64_t i = 0; i < n; ++i) {
    record_buf[10] = static_cast<std::byte>(i);
    bench::do_not_optimize(tx.seal(content_type::application_data,
                                   std::span(record_buf).subspan(5, max_plaintext), 0, record_buf));
  }
}

template <class S>
void open_loop(std::uint64_t n, crypto::cpu_features cpu = {}) {
  const auto sec = secret_for<S>();
  record_protection<S> tx(sec, cpu), rx(sec, cpu);
  const auto size = record_protection<S>::sealed_size(max_plaintext);
  n = smoke_iterations(n);
  for (std::uint64_t i = 0; i < n; ++i) {
    // Each open needs a record sealed at its sequence number: seal outside the measured
    // work would need a queue; sealing too is the honest round-trip cost, so the open
    // benchmark reports seal + open and the seal benchmark seal alone.
    (void)tx.seal(content_type::application_data, std::span(opened_buf).subspan(5, max_plaintext),
                  0, opened_buf);
    receive_rules rules;
    bench::do_not_optimize(rx.open(std::span(opened_buf).first(size), rules));
  }
}

// A host without the instructions runs nothing (its line reads 0): the portable path is
// not what the case names.
template <class S>
void seal_cpu(std::uint64_t n) {
  if (const auto cpu = host_aes(); cpu.aes && cpu.clmul)
    seal_loop<S>(n, cpu);
}
template <class S>
void open_cpu(std::uint64_t n) {
  if (const auto cpu = host_aes(); cpu.aes && cpu.clmul)
    open_loop<S>(n, cpu);
}

// --- One side of a handshake -----------------------------------------------------------
// Both sides run once and what they sent is kept. A side whose generator starts from the
// same seed draws the same random and key share, so the kept flight of its peer is valid
// for it again: each iteration builds one endpoint and feeds it the flight. The generator's
// instantiation (a few HMACs) is part of an iteration. Suite TLS_AES_128_GCM_SHA256 with
// the host's AES, X25519, an ECDSA P-256 certificate of two levels.

using offer = provider<suite_list<aes_128_gcm_sha256>, group_list<x25519>,
                       scheme_list<ecdsa_secp256r1_sha256>>;
using signer = crypto::ecdsa_p256_sha256::signer;
using server_side = server<offer, signer>;
using client_side = client<offer>;
using bytes = std::vector<std::byte>;

[[noreturn]] void broken(const char* what) {
  std::fprintf(stderr, "tls_bench: %s\n", what);
  std::exit(1);
}

struct seeded_drbg {
  explicit seeded_drbg(std::uint64_t seed)
      : source(seed),
        drbg(std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(source)}))) {
  }
  seeded_drbg(const seeded_drbg&) = delete;
  seeded_drbg& operator=(const seeded_drbg&) = delete;
  random::seeded_source source;
  crypto::hmac_drbg drbg;
};

class handshake_pair {
public:
  explicit handshake_pair(bool resumed) {
    if (!tickets_.rotate(ticket_random_.drbg))
      broken("no ticket key");
    run_once();
    if (!resumed)
      return;
    session_ = client_ticket_.clone();
    kept_ticket_ = ticket_;
    session_->ticket = kept_ticket_;
    run_once();
    if (!resumed_)
      broken("the second handshake did not resume");
  }

  // One server: the kept ClientHello in, its flight out, the kept Finished in.
  void server_once() {
    seeded_drbg random(server_seed);
    server_side s(server_config_for(random), server_storage_);
    bytes& in = scratch_;
    in = hello_;
    feed(s, in, nullptr);
    in = finished_;
    feed(s, in, nullptr);
    if (!s.connected())
      broken("the server did not connect");
  }

  // One client: its ClientHello out, the kept server flight in, its Finished out.
  void client_once() {
    seeded_drbg random(client_seed);
    client_side c(client_config_for(random), client_storage_);
    if (!c.start(out_))
      broken("no ClientHello");
    scratch_ = flight_;
    feed(c, scratch_, nullptr);
    if (!c.connected())
      broken("the client did not connect");
  }

private:
  static constexpr std::uint64_t client_seed = 1, server_seed = 2;

  server_config<offer, signer> server_config_for(seeded_drbg& random) {
    return {.random = random.drbg,
            .clock = clock_ref(clock_),
            .certificates = chain_,
            .key = key_,
            .tickets = ticket_ref(tickets_),
            .cpu = host_aes()};
  }
  client_config<offer, x509_authenticator<offer::schemes>> client_config_for(seeded_drbg& random) {
    return {.random = random.drbg,
            .clock = clock_ref(clock_),
            .authenticator = authenticator_,
            .server_name = "server.test",
            .resume = session_ ? &*session_ : nullptr,
            .cpu = host_aes()};
  }

  // Feeds `in` to an endpoint until it needs more. What it writes goes to `sent`, unless
  // null; a ticket's bytes go to `ticket_`.
  template <class E>
  void feed(E& e, std::span<std::byte> in, bytes* sent) {
    for (;;) {
      const step st = e.receive(in, out_);
      if (st.what == event::failed)
        broken("a handshake failed");
      if (sent != nullptr)
        sent->insert(sent->end(), out_.begin(),
                     out_.begin() + static_cast<std::ptrdiff_t>(st.written));
      if (st.what == event::ticket)
        ticket_.assign(st.data.begin(), st.data.end());
      in = in.subspan(st.consumed);
      if (st.consumed == 0 && st.written == 0 && st.what == event::none)
        return;
    }
  }

  // Both sides once, offering session_ when there is one; keeps each side's flight and the
  // session the server's ticket gave.
  void run_once() {
    seeded_drbg client_random(client_seed), server_random(server_seed);
    client_side c(client_config_for(client_random), client_storage_);
    server_side s(server_config_for(server_random), server_storage_);
    const auto hello = c.start(out_);
    if (!hello)
      broken("no ClientHello");
    hello_.assign(out_.begin(), out_.begin() + static_cast<std::ptrdiff_t>(*hello));
    flight_.clear();
    finished_.clear();
    bytes in = hello_;
    feed(s, in, &flight_);
    in = flight_;
    feed(c, in, &finished_);
    in = finished_;
    bytes after;
    feed(s, in, &after);
    feed(c, after, nullptr);
    if (!c.connected() || !s.connected())
      broken("no connection");
    resumed_ = c.resumed() && s.resumed();
    client_ticket_ = c.ticket().clone();
  }

  example::fixed_clock clock_;
  bytes leaf_ = example::unhex(example::leaf_hex), root_ = example::unhex(example::root_hex);
  std::span<const std::byte> chain_[1] = {leaf_};
  signer key_ = std::move(*signer::from_private(example::leaf_key()));
  x509::certificate anchors_[1] = {*x509::parse_trust_anchor(root_)};
  x509_authenticator<offer::schemes> authenticator_{anchors_};
  seeded_drbg ticket_random_{3};
  ticket_keys<> tickets_;
  std::optional<session> session_; // what a client offers: set for a resumed handshake only
  session client_ticket_;
  bytes ticket_, kept_ticket_;
  bool resumed_ = false;
  bytes hello_, flight_, finished_, scratch_;
  bytes server_storage_ = bytes(4096), client_storage_ = bytes(16384);
  bytes out_ = bytes(2 * max_record + 4096);
};

} // namespace

BENCHMARK("tls: seal 16 KiB record, aes-128-gcm (portable)", n) {
  seal_loop<aes_128_gcm_sha256>(n);
}
BENCHMARK("tls: seal 16 KiB record, aes-256-gcm (portable)", n) {
  seal_loop<aes_256_gcm_sha384>(n);
}
BENCHMARK("tls: seal 16 KiB record, aes-128-gcm (cpu)", n) { seal_cpu<aes_128_gcm_sha256>(n); }
BENCHMARK("tls: seal 16 KiB record, aes-256-gcm (cpu)", n) { seal_cpu<aes_256_gcm_sha384>(n); }
BENCHMARK("tls: seal 16 KiB record, chacha20-poly1305", n) {
  seal_loop<chacha20_poly1305_sha256>(n);
}
BENCHMARK("tls: seal+open 16 KiB record, aes-128-gcm (portable)", n) {
  open_loop<aes_128_gcm_sha256>(n);
}
BENCHMARK("tls: seal+open 16 KiB record, aes-256-gcm (portable)", n) {
  open_loop<aes_256_gcm_sha384>(n);
}
BENCHMARK("tls: seal+open 16 KiB record, aes-128-gcm (cpu)", n) { open_cpu<aes_128_gcm_sha256>(n); }
BENCHMARK("tls: seal+open 16 KiB record, aes-256-gcm (cpu)", n) { open_cpu<aes_256_gcm_sha384>(n); }
BENCHMARK("tls: seal+open 16 KiB record, chacha20-poly1305", n) {
  open_loop<chacha20_poly1305_sha256>(n);
}

BENCHMARK("tls: full handshake, server", n) {
  static handshake_pair h(false);
  for (std::uint64_t i = 0; i < smoke_iterations(n); ++i)
    h.server_once();
}
BENCHMARK("tls: resumed handshake, server", n) {
  static handshake_pair h(true);
  for (std::uint64_t i = 0; i < smoke_iterations(n); ++i)
    h.server_once();
}
BENCHMARK("tls: full handshake, client", n) {
  static handshake_pair h(false);
  for (std::uint64_t i = 0; i < smoke_iterations(n); ++i)
    h.client_once();
}
BENCHMARK("tls: resumed handshake, client", n) {
  static handshake_pair h(true);
  for (std::uint64_t i = 0; i < smoke_iterations(n); ++i)
    h.client_once();
}

VTR_BENCH_MAIN
