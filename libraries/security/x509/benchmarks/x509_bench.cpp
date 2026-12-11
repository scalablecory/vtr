// Parsing and validating a three-certificate chain (root, intermediate, leaf: ECDSA
// P-256), the work a TLS client does per handshake besides the signature checks
// themselves. The verifier here accepts every signature, so the numbers are x509's own
// cost; signature verification is crypto's.
#include <cstddef>
#include <vtr/bench/bench.hpp>
#include <vtr/x509/path.hpp>

#include "../examples/chain.hpp"

using namespace vtr;

namespace {

struct accept_all {
  bool verify(x509::signature_algorithm, const x509::public_key_view&, x509::bytes, x509::bytes) {
    return true;
  }
};

} // namespace

BENCHMARK("x509: parse a leaf certificate", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(x509::parse(x509::example::leaf()));
}

BENCHMARK("x509: validate leaf + intermediate to a root, with the host name", n) {
  const auto root = x509::parse_trust_anchor(x509::example::root());
  const x509::bytes chain[] = {x509::example::leaf(), x509::example::intermediate()};
  const auto id = x509::reference_identity::from_host("www.example.com");
  accept_all v;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(
        x509::verify_chain<4>(chain, std::span(&*root, 1), x509::example::now, *id, v));
}

VTR_BENCH_MAIN
