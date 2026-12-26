// Fuzzes path validation with attacker-chosen certificate chains and trust stores. Input:
// one byte holding the number of anchors (low two bits) and the verifier's behaviour (bit
// 2: accept every signature, else accept those whose last signature byte is even; bits 3 and
// 4: which certificates a second verifier distrusts), then
// certificates as a 16-bit big-endian length and that many DER bytes; the first ones are
// the anchors, the rest the peer's chain. The search must end within its signature budget
// and, on success, name a path that is consistent (leaf first, each certificate once).
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/x509/path.hpp>

namespace {

using namespace vtr::x509;

struct fuzz_verifier {
  bool accept_all = true;
  std::size_t calls = 0;
  bool verify(signature_algorithm, const public_key_view&, bytes, bytes signature) {
    ++calls;
    return accept_all || signature.empty() || (static_cast<unsigned>(signature.back()) & 1) == 0;
  }
};

// Distrusts a quarter of all certificates, by their last byte.
struct picky_verifier {
  fuzz_verifier& signatures;
  unsigned quarter;
  bool verify(signature_algorithm a, const public_key_view& k, bytes m, bytes s) {
    return signatures.verify(a, k, m, s);
  }
  bool distrusts_der(bytes der) const { return (static_cast<unsigned>(der.back()) & 3) == quarter; }
  bool distrusts(const certificate& cert) const { return distrusts_der(cert.der); }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  const auto in = std::as_bytes(std::span(data, size));
  const std::size_t n_anchors = data[0] & 3;
  fuzz_verifier v;
  v.accept_all = (data[0] & 4) != 0;
  std::vector<bytes> blobs;
  std::size_t p = 1;
  while (p + 2 <= size && blobs.size() < 16) {
    const std::size_t len = (std::size_t{data[p]} << 8) | data[p + 1];
    p += 2;
    if (len > size - p)
      break;
    blobs.push_back(in.subspan(p, len));
    p += len;
  }
  std::vector<certificate> anchors;
  std::size_t i = 0;
  for (; i < blobs.size() && i < n_anchors; ++i)
    if (auto a = parse_trust_anchor(blobs[i]))
      anchors.push_back(*a);
  const std::span<const bytes> chain = std::span(blobs).subspan(i);
  static const auto id = reference_identity::from_host("example.com");
  verify_options o;
  o.max_signature_checks = 16;
  // A fixed time inside the seed certificates' validity (2026-06-01).
  const der::seconds now = der::days_from_civil(2026, 6, 1) * 86400;
  auto r = verify_chain<8>(chain, anchors, now, *id, v, o);
  if (v.calls > o.max_signature_checks)
    __builtin_trap();
  if (r) {
    if (r->length == 0 || r->length > chain.size() || r->peer_index[0] != 0 ||
        r->anchor >= anchors.size())
      __builtin_trap();
    for (std::size_t a = 0; a < r->length; ++a)
      for (std::size_t b = a + 1; b < r->length; ++b)
        if (r->peer_index[a] == r->peer_index[b])
          __builtin_trap();
  }
  (void)verify_chain<8>(chain, anchors, now, reference_identity::none(), v, o);
  // The same with a system that distrusts some of them.
  picky_verifier picky{v, (data[0] >> 3) & 3U};
  std::size_t at = chain.size();
  r = verify_chain<8>(chain, anchors, now, reference_identity::none(), picky, o, &at);
  if (r) {
    for (std::size_t a = 0; a < r->length; ++a)
      if (picky.distrusts_der(chain[r->peer_index[a]]))
        __builtin_trap();
  } else if (r.error() == error::distrusted) {
    if (at >= chain.size() || !picky.distrusts_der(chain[at]))
      __builtin_trap();
  }
  return 0;
}
