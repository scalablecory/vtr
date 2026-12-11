// Fuzzes the DER reader and the certificate parser with attacker-chosen bytes (a peer's
// Certificate message carries them): a parse must succeed or fail without reading outside
// the input, every view it returns must lie inside the input, and the iterators and the
// host matcher must run over whatever it accepted. The DER reader also walks the input as
// a tree of elements.
#include <cstdint>
#include <span>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>

namespace {

using namespace vtr::x509;

const std::byte* lo;
const std::byte* hi;

void inside(bytes b) {
  if (!b.empty() && (b.data() < lo || b.data() + b.size() > hi))
    __builtin_trap();
}

void walk(bytes in, int depth) {
  der::reader r{in};
  while (!r.empty()) {
    auto e = r.next();
    if (!e)
      return;
    inside(e->encoding);
    if (e->content.data() + e->content.size() != e->encoding.data() + e->encoding.size())
      __builtin_trap();
    if ((e->tag & der::tag::constructed) != 0 && depth < 16)
      walk(e->content, depth + 1);
    else if (e->tag == der::tag::utc_time || e->tag == der::tag::generalized_time)
      (void)der::decode_time(e->tag, e->content);
  }
}

void check(const certificate& c) {
  for (bytes b : {c.der, c.tbs, c.signature_algorithm_id, c.signature, c.serial, c.issuer,
                  c.subject, c.key.spki, c.key.key, c.key.rsa_modulus, c.key.rsa_exponent, c.san,
                  c.permitted, c.excluded, c.subject_key_id, c.authority_key_id})
    inside(b);
  for_each_name(c.san, [](const general_name& n) {
    inside(n.value);
    return true;
  });
  for (bytes t : {c.permitted, c.excluded})
    for_each_subtree(t, [](const general_name& n) {
      inside(n.value);
      return true;
    });
  static const auto dns = reference_identity::from_host("www.example.com");
  static const auto ip = reference_identity::from_host("192.0.2.1");
  (void)match_host(c, *dns);
  (void)match_host(c, *ip);
  std::byte rs[96];
  (void)decode_ecdsa_signature(c.signature, rs);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto in = std::as_bytes(std::span(data, size));
  lo = in.data();
  hi = in.data() + in.size();
  walk(in, 0);
  if (auto c = parse(in))
    check(*c);
  if (auto c = parse_trust_anchor(in))
    check(*c);
  return 0;
}
