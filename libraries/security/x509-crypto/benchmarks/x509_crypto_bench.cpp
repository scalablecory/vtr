// Validating the example chain (root, intermediate, leaf: ECDSA P-256) with real
// signature checks: the per-handshake certificate cost of a TLS client, two P-256
// verifications plus x509's parsing and path checks (x509_bench has the latter alone).
#include <cstddef>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

#include "chain.hpp"

using namespace vtr;

namespace {
// A P-256 verification takes milliseconds in a debug build: the smoke run (which only
// checks that the benchmarks run) does ten of each instead of a thousand.
std::uint64_t iterations(std::uint64_t n) { return bench::size<std::uint64_t>(n < 10 ? n : 10, n); }
} // namespace

BENCHMARK("x509-crypto: validate leaf + intermediate to a root, ECDSA P-256", n) {
  const auto root = x509::parse_trust_anchor(x509::example::root());
  const x509::bytes chain[] = {x509::example::leaf(), x509::example::intermediate()};
  const auto id = x509::reference_identity::from_host("www.example.com");
  x509_crypto::verifier v;
  for (std::uint64_t i = 0; i < iterations(n); ++i)
    bench::do_not_optimize(
        x509::verify_chain<4>(chain, std::span(&*root, 1), x509::example::now, *id, v));
}

BENCHMARK("x509-crypto: one ECDSA P-256 certificate signature", n) {
  const auto ica = x509::parse(x509::example::intermediate());
  const auto leaf = x509::parse(x509::example::leaf());
  x509_crypto::verifier v;
  for (std::uint64_t i = 0; i < iterations(n); ++i)
    bench::do_not_optimize(v.verify(leaf->sig_alg, ica->key, leaf->tbs, leaf->signature));
}

VTR_BENCH_MAIN
