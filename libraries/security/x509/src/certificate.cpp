#include <vtr/x509/certificate.hpp>
#include <vtr/x509/detail/oids.hpp>
#include <vtr/x509/hostname.hpp>

namespace vtr::x509 {

namespace {

namespace oid = detail::oid;
using der::reader;

#define VTR_X509_TRY(var, expr)                                                                    \
  auto var = (expr);                                                                               \
  if (!var)                                                                                        \
    return std::unexpected(var.error());

#define VTR_X509_CHECK(expr)                                                                       \
  do {                                                                                             \
    if (auto r_ = (expr); !r_)                                                                     \
      return std::unexpected(r_.error());                                                          \
  } while (0)

std::uint8_t u8(std::byte b) { return static_cast<std::uint8_t>(b); }

// Whether `s` is well-formed UTF-8 (RFC 3629 3: shortest forms, no surrogates, at most
// U+10FFFF).
bool valid_utf8(bytes s) {
  std::size_t i = 0;
  while (i < s.size()) {
    const std::uint32_t c = u8(s[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    std::size_t n;
    std::uint32_t cp, min;
    if ((c & 0xe0) == 0xc0) {
      n = 1;
      cp = c & 0x1f;
      min = 0x80;
    } else if ((c & 0xf0) == 0xe0) {
      n = 2;
      cp = c & 0x0f;
      min = 0x800;
    } else if ((c & 0xf8) == 0xf0) {
      n = 3;
      cp = c & 0x07;
      min = 0x10000;
    } else {
      return false;
    }
    if (s.size() - i <= n)
      return false;
    for (std::size_t k = 1; k <= n; ++k) {
      const std::uint32_t b = u8(s[i + k]);
      if ((b & 0xc0) != 0x80)
        return false;
      cp = (cp << 6) | (b & 0x3f);
    }
    if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
      return false;
    i += n + 1;
  }
  return true;
}

// X.680 41.4 PrintableString, with '*' and '&', which certificates in service carry in
// common names and organization names (Go accepts both too).
bool printable(std::uint8_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
         c == ' ' || c == '\'' || c == '(' || c == ')' || c == '+' || c == ',' || c == '-' ||
         c == '.' || c == '/' || c == ':' || c == '=' || c == '?' || c == '*' || c == '&';
}

// An attribute value of a string type, checked against its type's character set (X.680
// 41, 43): PrintableString, NumericString, IA5String, VisibleString, UTF8String, BMPString
// (UCS-2: even length, no surrogates) and UniversalString (UCS-4). Another type
// (TeletexString, a non-string) is not interpreted. A constructed string is not DER.
result<void> check_string(const der::element& v) {
  constexpr std::uint8_t numeric = 0x12, teletex = 0x14, visible = 0x1a, universal = 0x1c,
                         bmp = 0x1e;
  const std::uint8_t number = v.tag & 0x1f;
  if ((v.tag & 0xc0) == 0 && (v.tag & der::tag::constructed) != 0 &&
      (number == (der::tag::utf8_string & 0x1f) || (number >= numeric && number <= bmp)))
    return std::unexpected(error::bad_tag);
  auto all = [&](auto ok) {
    for (auto b : v.content)
      if (!ok(u8(b)))
        return false;
    return true;
  };
  bool good = true;
  switch (v.tag) {
  case der::tag::printable_string:
    good = all(printable);
    break;
  case numeric:
    good = all([](std::uint8_t c) { return (c >= '0' && c <= '9') || c == ' '; });
    break;
  case der::tag::ia5_string:
    good = all([](std::uint8_t c) { return c < 0x80; });
    break;
  case visible:
    good = all([](std::uint8_t c) { return c >= 0x20 && c < 0x7f; });
    break;
  case der::tag::utf8_string:
    good = valid_utf8(v.content);
    break;
  case bmp:
  case universal: {
    const std::size_t unit = v.tag == bmp ? 2 : 4;
    good = v.content.size() % unit == 0;
    for (std::size_t i = 0; good && i < v.content.size(); i += unit) {
      std::uint32_t cp = 0;
      for (std::size_t k = 0; k < unit; ++k)
        cp = (cp << 8) | u8(v.content[i + k]);
      good = cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff);
    }
    break;
  }
  case teletex:
  default:
    break;
  }
  if (!good)
    return std::unexpected(error::bad_string);
  return {};
}

// Name ::= SEQUENCE OF RelativeDistinguishedName; RDN ::= SET SIZE (1..MAX) OF
// AttributeTypeAndValue ::= SEQUENCE { type OID, value ANY }. String values are checked
// against their type (check_string); names compare byte for byte in path building.
result<void> check_name(bytes encoding) {
  reader outer{encoding};
  VTR_X509_TRY(name, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  while (!name->empty()) {
    VTR_X509_TRY(rdn, name->enter(der::tag::set));
    if (rdn->empty())
      return std::unexpected(error::bad_name);
    while (!rdn->empty()) {
      VTR_X509_TRY(atv, rdn->enter(der::tag::sequence));
      VTR_X509_CHECK(atv->oid());
      VTR_X509_TRY(value, atv->next());
      VTR_X509_CHECK(atv->finish());
      VTR_X509_CHECK(check_string(*value));
    }
  }
  return {};
}

bool ia5(bytes b) {
  for (auto c : b)
    if (u8(c) >= 0x80)
      return false;
  return true;
}

// One GeneralName; `constraint` selects the nameConstraints forms (iPAddress with a mask,
// dNSName constraint syntax).
result<void> check_general_name(const der::element& e, bool constraint) {
  const std::uint8_t cls = e.tag & 0xc0, number = e.tag & 0x1f;
  const bool constructed = (e.tag & der::tag::constructed) != 0;
  if (cls != 0x80 || number > 8)
    return std::unexpected(error::bad_extension);
  const auto type = static_cast<name_type>(number);
  switch (type) {
  case name_type::other_name: { // [0] { type-id OID, value [0] EXPLICIT ANY }
    if (!constructed)
      return std::unexpected(error::bad_tag);
    reader r{e.content};
    VTR_X509_CHECK(r.oid());
    VTR_X509_CHECK(r.read(der::tag::context_constructed(0)));
    return r.finish();
  }
  case name_type::x400_address:
  case name_type::edi_party_name:
    if (!constructed)
      return std::unexpected(error::bad_tag);
    return {};
  case name_type::directory_name: { // [4] EXPLICIT Name
    if (!constructed)
      return std::unexpected(error::bad_tag);
    reader r{e.content};
    VTR_X509_TRY(n, r.next());
    VTR_X509_CHECK(r.finish());
    return check_name(n->encoding);
  }
  case name_type::registered_id:
    if (constructed)
      return std::unexpected(error::bad_tag);
    return der::check_oid(e.content);
  case name_type::rfc822_name:
  case name_type::uri:
    if (constructed)
      return std::unexpected(error::bad_tag);
    if (!ia5(e.content))
      return std::unexpected(error::bad_string);
    return {};
  case name_type::dns_name: {
    if (constructed)
      return std::unexpected(error::bad_tag);
    if (!ia5(e.content))
      return std::unexpected(error::bad_string);
    const auto s = der::as_chars(e.content);
    if (constraint ? !valid_dns_constraint(s) : !valid_dns_name(s, true))
      return std::unexpected(error::bad_extension);
    return {};
  }
  case name_type::ip_address: {
    if (constructed)
      return std::unexpected(error::bad_tag);
    const auto n = e.content.size();
    if (!constraint)
      return n == 4 || n == 16 ? result<void>{} : std::unexpected(error::bad_extension);
    if (n != 8 && n != 32)
      return std::unexpected(error::bad_extension);
    // The mask (second half) must be a prefix: ones, then zeros.
    bool zero_seen = false;
    for (std::size_t i = n / 2; i < n; ++i)
      for (int bit = 7; bit >= 0; --bit) {
        const bool one = ((u8(e.content[i]) >> bit) & 1) != 0;
        if (one && zero_seen)
          return std::unexpected(error::bad_extension);
        zero_seen = zero_seen || !one;
      }
    return {};
  }
  }
  return std::unexpected(error::bad_extension);
}

// GeneralNames ::= SEQUENCE SIZE (1..MAX) OF GeneralName. Returns the content.
result<bytes> check_general_names(bytes value, std::size_t max) {
  reader outer{value};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  const bytes content = seq->remaining();
  if (seq->empty())
    return std::unexpected(error::bad_extension);
  std::size_t n = 0;
  while (!seq->empty()) {
    VTR_X509_TRY(e, seq->next());
    if (++n > max)
      return std::unexpected(error::too_many_names);
    VTR_X509_CHECK(check_general_name(*e, false));
  }
  return content;
}

// GeneralSubtrees ::= SEQUENCE SIZE (1..MAX) OF GeneralSubtree { base GeneralName,
// minimum [0] DEFAULT 0, maximum [1] OPTIONAL }. RFC 5280 4.2.1.10: minimum MUST be zero
// (so absent in DER) and maximum absent.
result<void> check_subtrees(bytes content, std::size_t& count, std::size_t max) {
  reader r{content};
  if (r.empty())
    return std::unexpected(error::bad_extension);
  while (!r.empty()) {
    VTR_X509_TRY(sub, r.enter(der::tag::sequence));
    VTR_X509_TRY(base, sub->next());
    if (!sub->empty())
      return std::unexpected(error::bad_extension);
    if (++count > max)
      return std::unexpected(error::too_many_subtrees);
    VTR_X509_CHECK(check_general_name(*base, true));
  }
  return {};
}

// The hash of an RSASSA-PSS AlgorithmIdentifier's parameters (RFC 4055 3.1), given that
// MGF1 uses the same hash and the salt is the hash's length; unsupported otherwise.
result<signature_algorithm> pss_algorithm(reader params) {
  // hashAlgorithm [0] EXPLICIT AlgorithmIdentifier: the SHA-1 default is unsupported.
  auto hash_alg = [](reader& r) -> result<int> {
    VTR_X509_TRY(id, r.enter(der::tag::sequence));
    VTR_X509_TRY(o, id->oid());
    if (!id->empty()) // parameters: NULL or absent (RFC 4055 2.1)
      VTR_X509_CHECK(id->null());
    VTR_X509_CHECK(id->finish());
    if (oid::is(*o, oid::sha256))
      return 256;
    if (oid::is(*o, oid::sha384))
      return 384;
    if (oid::is(*o, oid::sha512))
      return 512;
    return 0;
  };
  VTR_X509_TRY(seq, params.enter(der::tag::sequence));
  VTR_X509_CHECK(params.finish());
  if (seq->peek() != der::tag::context_constructed(0))
    return signature_algorithm::unsupported;
  VTR_X509_TRY(h0, seq->enter(der::tag::context_constructed(0)));
  VTR_X509_TRY(hash, hash_alg(*h0));
  VTR_X509_CHECK(h0->finish());
  if (seq->peek() != der::tag::context_constructed(1))
    return signature_algorithm::unsupported;
  VTR_X509_TRY(m0, seq->enter(der::tag::context_constructed(1)));
  VTR_X509_TRY(mgf, m0->enter(der::tag::sequence));
  VTR_X509_CHECK(m0->finish());
  VTR_X509_TRY(mgf_oid, mgf->oid());
  if (!oid::is(*mgf_oid, oid::mgf1))
    return signature_algorithm::unsupported;
  VTR_X509_TRY(mgf_hash, hash_alg(*mgf));
  VTR_X509_CHECK(mgf->finish());
  if (seq->peek() != der::tag::context_constructed(2))
    return signature_algorithm::unsupported;
  VTR_X509_TRY(s0, seq->enter(der::tag::context_constructed(2)));
  VTR_X509_TRY(salt_bytes, s0->integer());
  VTR_X509_CHECK(s0->finish());
  VTR_X509_TRY(salt, der::to_u64(*salt_bytes));
  if (!seq->empty()) { // trailerField: its only value is the default, so DER omits it
    return std::unexpected(error::bad_algorithm_parameters);
  }
  if (*hash == 0 || *mgf_hash != *hash || *salt != static_cast<std::uint64_t>(*hash / 8))
    return signature_algorithm::unsupported;
  return *hash == 256   ? signature_algorithm::rsa_pss_sha256
         : *hash == 384 ? signature_algorithm::rsa_pss_sha384
                        : signature_algorithm::rsa_pss_sha512;
}

// AlgorithmIdentifier of a signature (RFC 5280 4.1.1.2; RFC 4055, 5758, 8410).
result<signature_algorithm> parse_signature_algorithm(bytes encoding) {
  reader outer{encoding};
  VTR_X509_TRY(id, outer.enter(der::tag::sequence));
  VTR_X509_TRY(o, id->oid());
  const bytes params = id->remaining();
  auto no_params = [&](signature_algorithm a) -> result<signature_algorithm> {
    if (!params.empty())
      return std::unexpected(error::bad_algorithm_parameters);
    return a;
  };
  auto null_params = [&](signature_algorithm a) -> result<signature_algorithm> {
    reader p{params};
    if (!p.null() || !p.finish())
      return std::unexpected(error::bad_algorithm_parameters);
    return a;
  };
  if (oid::is(*o, oid::ecdsa_sha256))
    return no_params(signature_algorithm::ecdsa_sha256);
  if (oid::is(*o, oid::ecdsa_sha384))
    return no_params(signature_algorithm::ecdsa_sha384);
  if (oid::is(*o, oid::ed25519))
    return no_params(signature_algorithm::ed25519);
  if (oid::is(*o, oid::sha256_with_rsa))
    return null_params(signature_algorithm::rsa_pkcs1_sha256);
  if (oid::is(*o, oid::sha384_with_rsa))
    return null_params(signature_algorithm::rsa_pkcs1_sha384);
  if (oid::is(*o, oid::sha512_with_rsa))
    return null_params(signature_algorithm::rsa_pkcs1_sha512);
  if (oid::is(*o, oid::rsassa_pss)) {
    auto a = pss_algorithm(reader{params});
    if (!a)
      return std::unexpected(error::bad_algorithm_parameters);
    return *a;
  }
  // Another algorithm: its parameters are a single element or nothing.
  if (!id->empty()) {
    VTR_X509_CHECK(id->next());
    VTR_X509_CHECK(id->finish());
  }
  return signature_algorithm::unsupported;
}

// The number of significant bits of a big-endian magnitude without a leading zero.
std::size_t bit_length(bytes m) {
  if (m.empty())
    return 0;
  std::size_t bits = (m.size() - 1) * 8;
  for (auto top = u8(m[0]); top != 0; top >>= 1)
    ++bits;
  return bits;
}

// A positive INTEGER's magnitude without the sign octet.
result<bytes> positive(bytes integer) {
  if (u8(integer[0]) >= 0x80)
    return std::unexpected(error::bad_public_key);
  if (u8(integer[0]) == 0)
    integer = integer.subspan(1);
  if (integer.empty())
    return std::unexpected(error::bad_public_key);
  return integer;
}

// SubjectPublicKeyInfo ::= SEQUENCE { algorithm AlgorithmIdentifier, subjectPublicKey BIT
// STRING }.
result<public_key_view> parse_public_key(bytes encoding) {
  public_key_view k;
  k.spki = encoding;
  reader outer{encoding};
  VTR_X509_TRY(spki, outer.enter(der::tag::sequence));
  VTR_X509_TRY(alg, spki->enter(der::tag::sequence));
  VTR_X509_TRY(bits, spki->bits());
  VTR_X509_CHECK(spki->finish());
  VTR_X509_TRY(o, alg->oid());
  if (oid::is(*o, oid::ec_public_key)) {
    // ECParameters: only namedCurve (RFC 5480 2.1.1); implicit and specified curves are
    // unsupported.
    if (alg->peek() != der::tag::oid) {
      VTR_X509_CHECK(alg->next());
      VTR_X509_CHECK(alg->finish());
      return k;
    }
    VTR_X509_TRY(curve, alg->oid());
    VTR_X509_CHECK(alg->finish());
    std::size_t coord;
    if (oid::is(*curve, oid::p256)) {
      k.algorithm = key_algorithm::ec_p256;
      coord = 32;
    } else if (oid::is(*curve, oid::p384)) {
      k.algorithm = key_algorithm::ec_p384;
      coord = 48;
    } else {
      return k; // another curve
    }
    if (bits->unused_bits != 0)
      return std::unexpected(error::bad_public_key);
    if (bits->data.size() != 1 + 2 * coord || u8(bits->data[0]) != 0x04) {
      // A compressed point is unsupported; any other form is malformed.
      if (bits->data.size() == 1 + coord && (u8(bits->data[0]) == 2 || u8(bits->data[0]) == 3)) {
        k.algorithm = key_algorithm::unsupported;
        return k;
      }
      return std::unexpected(error::bad_public_key);
    }
    k.key = bits->data;
    return k;
  }
  if (oid::is(*o, oid::ed25519)) {
    if (!alg->empty()) // RFC 8410 3: parameters absent
      return std::unexpected(error::bad_algorithm_parameters);
    if (bits->unused_bits != 0 || bits->data.size() != 32)
      return std::unexpected(error::bad_public_key);
    k.algorithm = key_algorithm::ed25519;
    k.key = bits->data;
    return k;
  }
  if (oid::is(*o, oid::rsa_encryption)) {
    if (!alg->null() || !alg->finish()) // RFC 3279 2.3.1: NULL
      return std::unexpected(error::bad_algorithm_parameters);
    if (bits->unused_bits != 0)
      return std::unexpected(error::bad_public_key);
    // RSAPublicKey ::= SEQUENCE { modulus INTEGER, publicExponent INTEGER }
    reader kr{bits->data};
    VTR_X509_TRY(rsa, kr.enter(der::tag::sequence));
    VTR_X509_CHECK(kr.finish());
    VTR_X509_TRY(n, rsa->integer());
    VTR_X509_TRY(e, rsa->integer());
    VTR_X509_CHECK(rsa->finish());
    VTR_X509_TRY(modulus, positive(*n));
    VTR_X509_TRY(exponent, positive(*e));
    k.key = bits->data;
    k.rsa_modulus = *modulus;
    k.rsa_exponent = *exponent;
    const auto nbits = bit_length(*modulus);
    // An even modulus or exponent, or an exponent of 1, cannot be a working key.
    if ((u8(modulus->back()) & 1) == 0 || (u8(exponent->back()) & 1) == 0 ||
        (exponent->size() == 1 && u8((*exponent)[0]) == 1) || exponent->size() > 8)
      return std::unexpected(error::bad_public_key);
    if (nbits >= 2048 && nbits <= 4096 && nbits % 8 == 0)
      k.algorithm = key_algorithm::rsa;
    return k;
  }
  // Another algorithm (RSASSA-PSS keys, DSA, X25519, ML-DSA, ...): unsupported.
  return k;
}

struct extension {
  bytes id;
  bool critical;
  bytes value;
};

result<void> parse_basic_constraints(certificate& c, bytes v) {
  reader outer{v};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  if (seq->peek() == der::tag::boolean) {
    VTR_X509_TRY(ca, seq->boolean());
    if (!*ca) // DER omits the DEFAULT FALSE
      return std::unexpected(error::bad_extension);
    c.is_ca = true;
  }
  if (seq->peek() == der::tag::integer) {
    // RFC 5280 4.2.1.9: pathLenConstraint only with cA asserted.
    if (!c.is_ca)
      return std::unexpected(error::bad_extension);
    VTR_X509_TRY(n, seq->integer());
    if (u8((*n)[0]) >= 0x80) // INTEGER (0..MAX)
      return std::unexpected(error::bad_integer);
    // A value past 64 bits is legal and, like any past 2^32 - 2, no limit in practice.
    const auto len = der::to_u64(*n);
    c.max_path_length = !len || *len >= certificate::no_path_limit
                            ? certificate::no_path_limit - 1
                            : static_cast<std::uint32_t>(*len);
  }
  return seq->finish();
}

result<void> parse_key_usage(certificate& c, bytes v) {
  reader r{v};
  VTR_X509_TRY(bits, r.bits());
  VTR_X509_CHECK(r.finish());
  // A named bit list in DER has no trailing zero bits (X.690 11.2.2): the last bit
  // encoded is a one. An empty list is refused below.
  if (!bits->data.empty() && ((u8(bits->data.back()) >> bits->unused_bits) & 1) == 0)
    return std::unexpected(error::bad_bit_string);
  std::uint16_t ku = 0;
  for (std::size_t i = 0; i < bits->data.size() && i < 2; ++i)
    for (int b = 0; b < 8; ++b)
      if ((u8(bits->data[i]) >> (7 - b)) & 1)
        ku = static_cast<std::uint16_t>(ku | (1u << (i * 8 + static_cast<std::size_t>(b))));
  if (ku == 0) // RFC 5280 4.2.1.3: at least one bit set
    return std::unexpected(error::bad_extension);
  c.key_usage = ku;
  return {};
}

result<void> parse_eku(certificate& c, bytes v) {
  reader outer{v};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  if (seq->empty()) // SIZE (1..MAX)
    return std::unexpected(error::bad_extension);
  while (!seq->empty()) {
    VTR_X509_TRY(o, seq->oid());
    if (oid::is(*o, oid::server_auth))
      c.eku |= eku::server_auth;
    else if (oid::is(*o, oid::client_auth))
      c.eku |= eku::client_auth;
    else if (oid::is(*o, oid::any_eku))
      c.eku |= eku::any;
  }
  return {};
}

result<void> parse_name_constraints(certificate& c, bytes v, const parse_limits& limits) {
  reader outer{v};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  std::size_t count = 0;
  if (seq->peek() == der::tag::context_constructed(0)) {
    VTR_X509_TRY(p, seq->read(der::tag::context_constructed(0)));
    VTR_X509_CHECK(check_subtrees(p->content, count, limits.max_subtrees));
    c.has_permitted = true;
    c.permitted = p->content;
  }
  if (seq->peek() == der::tag::context_constructed(1)) {
    VTR_X509_TRY(x, seq->read(der::tag::context_constructed(1)));
    VTR_X509_CHECK(check_subtrees(x->content, count, limits.max_subtrees));
    c.has_excluded = true;
    c.excluded = x->content;
  }
  VTR_X509_CHECK(seq->finish());
  if (!c.has_permitted && !c.has_excluded) // RFC 5280 4.2.1.10: one MUST be present
    return std::unexpected(error::bad_extension);
  return {};
}

// AuthorityKeyIdentifier ::= SEQUENCE { keyIdentifier [0] OPTIONAL,
// authorityCertIssuer [1] GeneralNames OPTIONAL, authorityCertSerialNumber [2] OPTIONAL }
result<void> parse_aki(certificate& c, bytes v, const parse_limits& limits) {
  reader outer{v};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  // RFC 5280 4.2.1.1: the keyIdentifier MUST be included.
  if (seq->peek() != der::tag::context(0))
    return std::unexpected(error::bad_extension);
  VTR_X509_TRY(id, seq->read(der::tag::context(0)));
  c.authority_key_id = id->content;
  bool issuer = false;
  if (seq->peek() == der::tag::context_constructed(1)) {
    VTR_X509_TRY(names, seq->read(der::tag::context_constructed(1)));
    reader nr{names->content};
    std::size_t count = 0;
    while (!nr.empty()) {
      VTR_X509_TRY(n, nr.next());
      if (++count > limits.max_general_names)
        return std::unexpected(error::too_many_names);
      VTR_X509_CHECK(check_general_name(*n, false));
    }
    issuer = true;
  }
  if (seq->peek() == der::tag::context(2)) {
    VTR_X509_TRY(serial, seq->read(der::tag::context(2)));
    VTR_X509_CHECK(der::check_integer(serial->content));
    if (!issuer) // RFC 5280 4.2.1.1: both or neither
      return std::unexpected(error::bad_extension);
  } else if (issuer) {
    return std::unexpected(error::bad_extension);
  }
  return seq->finish();
}

// AuthorityInfoAccessSyntax ::= SEQUENCE SIZE (1..MAX) OF AccessDescription { accessMethod
// OID, accessLocation GeneralName }: checked for structure only.
result<void> check_aia(bytes v) {
  reader outer{v};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  if (seq->empty())
    return std::unexpected(error::bad_extension);
  while (!seq->empty()) {
    VTR_X509_TRY(ad, seq->enter(der::tag::sequence));
    VTR_X509_CHECK(ad->oid());
    VTR_X509_TRY(loc, ad->next());
    VTR_X509_CHECK(check_general_name(*loc, false));
    VTR_X509_CHECK(ad->finish());
  }
  return {};
}

result<void> parse_extension(certificate& c, const extension& x, const parse_limits& limits) {
  // Each known extension's own rule on criticality first (RFC 5280 4.2.1.x).
  if (oid::is(x.id, oid::basic_constraints)) {
    c.has_basic_constraints = true;
    c.basic_constraints_critical = x.critical;
    return parse_basic_constraints(c, x.value);
  }
  if (oid::is(x.id, oid::key_usage)) {
    c.has_key_usage = true;
    return parse_key_usage(c, x.value);
  }
  if (oid::is(x.id, oid::ext_key_usage)) {
    c.has_eku = true;
    return parse_eku(c, x.value);
  }
  if (oid::is(x.id, oid::subject_alt_name)) {
    c.has_san = true;
    c.san_critical = x.critical;
    VTR_X509_TRY(names, check_general_names(x.value, limits.max_general_names));
    c.san = *names;
    return {};
  }
  if (oid::is(x.id, oid::name_constraints)) {
    // RFC 5280 says critical; a non-critical one is still applied (decided: see README).
    c.has_name_constraints = true;
    return parse_name_constraints(c, x.value, limits);
  }
  if (oid::is(x.id, oid::authority_key_id)) {
    if (x.critical) // MUST be non-critical
      return std::unexpected(error::bad_extension);
    c.has_authority_key_id = true;
    return parse_aki(c, x.value, limits);
  }
  if (oid::is(x.id, oid::subject_key_id)) {
    if (x.critical) // MUST be non-critical
      return std::unexpected(error::bad_extension);
    reader r{x.value};
    VTR_X509_TRY(id, r.octets());
    VTR_X509_CHECK(r.finish());
    c.has_subject_key_id = true;
    c.subject_key_id = *id;
    return {};
  }
  if (oid::is(x.id, oid::authority_info_access)) {
    if (x.critical) // MUST be non-critical (RFC 5280 4.2.2.1)
      return std::unexpected(error::bad_extension);
    return check_aia(x.value);
  }
  if (x.critical)
    return std::unexpected(error::unknown_critical_extension);
  return {};
}

result<void> parse_extensions(certificate& c, bytes content, const parse_limits& limits) {
  reader outer{content};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  if (seq->empty()) // SIZE (1..MAX)
    return std::unexpected(error::bad_extension);
  const bytes all = seq->remaining();
  std::size_t count = 0;
  while (!seq->empty()) {
    if (++count > limits.max_extensions)
      return std::unexpected(error::too_many_extensions);
    VTR_X509_TRY(ext, seq->enter(der::tag::sequence));
    VTR_X509_TRY(id, ext->oid());
    bool critical = false;
    if (ext->peek() == der::tag::boolean) {
      VTR_X509_TRY(b, ext->boolean());
      if (!*b) // DER omits the DEFAULT FALSE
        return std::unexpected(error::bad_extension);
      critical = true;
    }
    VTR_X509_TRY(value, ext->octets());
    VTR_X509_CHECK(ext->finish());
    // Duplicates (RFC 5280 4.2): compare with every earlier extension. The count limit
    // bounds this at max_extensions^2 / 2 OID comparisons.
    reader prior{all};
    for (std::size_t i = 1; i < count; ++i) {
      auto p = prior.enter(der::tag::sequence);
      auto pid = p->oid();
      if (der::equal(*pid, *id))
        return std::unexpected(error::duplicate_extension);
    }
    VTR_X509_CHECK(parse_extension(c, extension{*id, critical, *value}, limits));
  }
  return {};
}

result<certificate> parse_impl(bytes input, const parse_limits& limits, bool anchor) {
  certificate c;
  reader top{input};
  VTR_X509_TRY(cert_el, top.read(der::tag::sequence));
  VTR_X509_CHECK(top.finish());
  c.der = cert_el->encoding;
  reader cert{cert_el->content};
  VTR_X509_TRY(tbs_el, cert.read(der::tag::sequence));
  c.tbs = tbs_el->encoding;
  VTR_X509_TRY(outer_alg, cert.read(der::tag::sequence));
  c.signature_algorithm_id = outer_alg->encoding;
  VTR_X509_TRY(sig, cert.bits());
  VTR_X509_CHECK(cert.finish());
  if (sig->unused_bits != 0)
    return std::unexpected(error::bad_bit_string);
  c.signature = sig->data;

  reader tbs{tbs_el->content};
  // version [0] EXPLICIT INTEGER DEFAULT v1
  c.version = 1;
  if (tbs.peek() == der::tag::context_constructed(0)) {
    VTR_X509_TRY(v, tbs.enter(der::tag::context_constructed(0)));
    VTR_X509_TRY(n, v->integer());
    VTR_X509_CHECK(v->finish());
    // v3 (the value 2) only: v1 is DER-encoded by omission; v2, the values past v3 (none
    // is defined), negative values and values too large for any integer are refused.
    if (n->size() != 1 || u8((*n)[0]) != 2)
      return std::unexpected(error::bad_version);
    c.version = 3;
  }
  if (c.version == 1 && !anchor)
    return std::unexpected(error::bad_version);
  // serialNumber: positive, at most 20 octets (RFC 5280 4.1.2.2). Not for an anchor: its
  // serial is never used, and roots in service have zero serials (Starfield G2).
  VTR_X509_TRY(serial, tbs.integer());
  c.serial = *serial;
  if (!anchor) {
    bytes magnitude = *serial;
    if (u8(magnitude[0]) >= 0x80)
      return std::unexpected(error::bad_serial);
    if (u8(magnitude[0]) == 0)
      magnitude = magnitude.subspan(1);
    if (magnitude.empty() || magnitude.size() > 20)
      return std::unexpected(error::bad_serial);
  }
  VTR_X509_TRY(inner_alg, tbs.read(der::tag::sequence));
  if (!der::equal(inner_alg->encoding, outer_alg->encoding))
    return std::unexpected(error::signature_algorithm_mismatch);
  VTR_X509_TRY(alg, parse_signature_algorithm(outer_alg->encoding));
  c.sig_alg = *alg;
  VTR_X509_TRY(issuer, tbs.read(der::tag::sequence));
  c.issuer = issuer->encoding;
  VTR_X509_CHECK(check_name(c.issuer));
  if (issuer->content.empty()) // RFC 5280 4.1.2.4: non-empty
    return std::unexpected(error::bad_name);
  VTR_X509_TRY(validity, tbs.enter(der::tag::sequence));
  VTR_X509_TRY(nb, validity->time());
  VTR_X509_TRY(na, validity->time());
  VTR_X509_CHECK(validity->finish());
  c.not_before = *nb;
  c.not_after = *na;
  VTR_X509_TRY(subject, tbs.read(der::tag::sequence));
  c.subject = subject->encoding;
  VTR_X509_CHECK(check_name(c.subject));
  VTR_X509_TRY(spki, tbs.read(der::tag::sequence));
  VTR_X509_TRY(key, parse_public_key(spki->encoding));
  c.key = *key;
  // issuerUniqueID [1] and subjectUniqueID [2], IMPLICIT BIT STRING, in that order: v2
  // and v3 only; checked as bit strings and otherwise ignored (RFC 5280 4.1.2.8).
  for (std::uint8_t n : {std::uint8_t{1}, std::uint8_t{2}}) {
    if (tbs.peek() == der::tag::context(n)) {
      if (c.version == 1)
        return std::unexpected(error::bad_version);
      VTR_X509_TRY(id, tbs.next());
      VTR_X509_CHECK(der::decode_bit_string(id->content));
    }
  }
  if (tbs.peek() == der::tag::context_constructed(3)) {
    if (c.version == 1)
      return std::unexpected(error::bad_version);
    VTR_X509_TRY(exts, tbs.read(der::tag::context_constructed(3)));
    VTR_X509_CHECK(parse_extensions(c, exts->content, limits));
  }
  VTR_X509_CHECK(tbs.finish());

  // Consistency rules between fields (RFC 5280 4.1.2.6, 4.2.1.3, 4.2.1.6, 4.2.1.10).
  if (c.is_ca && c.subject_empty())
    return std::unexpected(error::bad_name);
  if (c.subject_empty() && (!c.has_san || !c.san_critical))
    return std::unexpected(error::bad_extension);
  if ((c.key_usage & key_usage::key_cert_sign) != 0 && !c.is_ca)
    return std::unexpected(error::bad_extension);
  if (c.has_name_constraints && !c.is_ca)
    return std::unexpected(error::bad_extension);
  return c;
}

} // namespace

result<certificate> parse(bytes der, const parse_limits& limits) {
  return parse_impl(der, limits, false);
}

result<certificate> parse_trust_anchor(bytes der, const parse_limits& limits) {
  return parse_impl(der, limits, true);
}

result<void> decode_ecdsa_signature(bytes sig, std::span<std::byte> out) {
  reader outer{sig};
  VTR_X509_TRY(seq, outer.enter(der::tag::sequence));
  VTR_X509_CHECK(outer.finish());
  if (out.empty() || out.size() % 2 != 0)
    return std::unexpected(error::bad_integer);
  const std::size_t half = out.size() / 2;
  for (std::size_t part = 0; part < 2; ++part) {
    VTR_X509_TRY(v, seq->integer());
    bytes m = *v;
    if (u8(m[0]) >= 0x80)
      return std::unexpected(error::bad_integer);
    if (u8(m[0]) == 0)
      m = m.subspan(1);
    if (m.empty() || m.size() > half)
      return std::unexpected(error::bad_integer);
    auto dst = out.subspan(part * half, half);
    for (std::size_t i = 0; i < half; ++i)
      dst[i] = i < half - m.size() ? std::byte{0} : m[i - (half - m.size())];
  }
  return seq->finish();
}

} // namespace vtr::x509
