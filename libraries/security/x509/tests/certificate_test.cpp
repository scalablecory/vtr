// Certificate parsing against the profile (RFC 5280 section 4), with the generated
// certificates in tests/certs: each rule has a certificate it accepts and one it refuses.
#include "support.hpp"
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/certificate.hpp>

using namespace vtr::x509;
using namespace vtr::x509::testing;

namespace {

result<certificate> p(const std::string& name, const parse_limits& limits = {}) {
  return parse(der_of(name), limits);
}

std::string_view err_name(const std::string& name) {
  auto r = p(name);
  return r ? std::string_view("ok") : to_string(r.error());
}

std::size_t count_names(const certificate& c) {
  std::size_t n = 0;
  for_each_name(c.san, [&](const general_name&) {
    ++n;
    return true;
  });
  return n;
}

} // namespace

TEST_CASE("certificate: the base chain parses with its fields") {
  auto leaf = p("leaf");
  REQUIRE(leaf.has_value());
  CHECK_EQ(leaf->version, 3);
  CHECK(leaf->sig_alg == signature_algorithm::ecdsa_sha256);
  CHECK(leaf->key.algorithm == key_algorithm::ec_p256);
  CHECK_EQ(leaf->key.key.size(), 65u);
  CHECK_EQ(leaf->not_before, vtr::x509::der::days_from_civil(2025, 6, 1) * 86400);
  CHECK_EQ(leaf->not_after, vtr::x509::der::days_from_civil(2029, 6, 1) * 86400);
  CHECK(leaf->has_key_usage);
  CHECK_EQ(leaf->key_usage, key_usage::digital_signature);
  CHECK(leaf->has_eku);
  CHECK_EQ(leaf->eku, eku::server_auth);
  CHECK(leaf->has_san);
  CHECK_EQ(count_names(*leaf), 5u);
  CHECK(leaf->has_authority_key_id);
  CHECK_EQ(leaf->authority_key_id.size(), 20u);
  CHECK(leaf->has_subject_key_id);
  CHECK(!leaf->is_ca);
  CHECK(!leaf->self_issued());
  // The views point into the input.
  CHECK(leaf->der.data() == der_of("leaf").data());
  CHECK_EQ(leaf->der.size(), der_of("leaf").size());
  CHECK(leaf->tbs.data() > leaf->der.data());
  auto root = p("root");
  REQUIRE(root.has_value());
  CHECK(root->is_ca);
  CHECK(root->has_basic_constraints && root->basic_constraints_critical);
  CHECK_EQ(root->max_path_length, certificate::no_path_limit);
  CHECK_EQ(root->key_usage, key_usage::key_cert_sign | key_usage::crl_sign);
  CHECK(root->self_issued());
  auto ica = p("ica_pathlen0");
  REQUIRE(ica.has_value());
  CHECK_EQ(ica->max_path_length, 0u);
}

TEST_CASE("certificate: trailing data after the certificate is refused") {
  auto d = cert("leaf");
  d.push_back(std::byte{0});
  CHECK_EQ(to_string(parse(d).error()), "trailing_data");
}

TEST_CASE("certificate: every truncation of a certificate is refused") {
  const auto d = der_of("leaf");
  for (std::size_t n = 0; n < d.size(); ++n)
    CHECK(!parse(d.first(n)).has_value());
}

TEST_CASE("certificate: algorithms of the profile") {
  struct row {
    const char* name;
    signature_algorithm sig;
    key_algorithm key;
  };
  const row rows[] = {
      {"leaf384", signature_algorithm::ecdsa_sha384, key_algorithm::ec_p256},
      {"root384", signature_algorithm::ecdsa_sha384, key_algorithm::ec_p384},
      {"root_rsa", signature_algorithm::rsa_pkcs1_sha256, key_algorithm::rsa},
      {"leaf_rsa384", signature_algorithm::rsa_pkcs1_sha384, key_algorithm::ec_p256},
      {"leaf_rsa512", signature_algorithm::rsa_pkcs1_sha512, key_algorithm::ec_p256},
      {"leaf_pss256", signature_algorithm::rsa_pss_sha256, key_algorithm::ec_p256},
      {"leaf_pss384", signature_algorithm::rsa_pss_sha384, key_algorithm::ec_p256},
      {"leaf_pss512", signature_algorithm::rsa_pss_sha512, key_algorithm::ec_p256},
      {"leaf_ed25519", signature_algorithm::ed25519, key_algorithm::ed25519},
      {"leaf_rsa_key", signature_algorithm::ecdsa_sha256, key_algorithm::rsa},
  };
  for (const auto& r : rows) {
    auto c = p(r.name);
    REQUIRE(c.has_value());
    CHECK(c->sig_alg == r.sig);
    CHECK(c->key.algorithm == r.key);
  }
  auto rsa = p("root_rsa");
  CHECK_EQ(rsa->key.rsa_modulus.size(), 256u);
  CHECK_EQ(rsa->key.rsa_exponent.size(), 3u);
  CHECK_EQ(p("leaf_ed25519")->key.key.size(), 32u);
}

TEST_CASE("certificate: algorithms outside the profile parse as unsupported") {
  CHECK(p("leaf_ecdsa_sha512")->sig_alg == signature_algorithm::unsupported);
  CHECK(p("leaf_pss_salt_20")->sig_alg == signature_algorithm::unsupported);
  CHECK(p("key_explicit_curve")->key.algorithm == key_algorithm::unsupported);
  CHECK(p("key_compressed_point")->key.algorithm == key_algorithm::unsupported);
  CHECK(p("key_rsa1024")->key.algorithm == key_algorithm::unsupported);
}

TEST_CASE("certificate: wrong parameters of known algorithms are refused") {
  CHECK_EQ(err_name("leaf_pss_trailer"), "bad_algorithm_parameters");
  CHECK_EQ(err_name("leaf_rsa_no_null"), "bad_algorithm_parameters");
  CHECK_EQ(err_name("key_ed25519_with_params"), "bad_algorithm_parameters");
  CHECK_EQ(err_name("key_point_wrong_length"), "bad_public_key");
}

TEST_CASE("certificate: version 1 only as a trust anchor") {
  CHECK_EQ(err_name("v1_leaf"), "bad_version");
  auto anchor = parse_trust_anchor(der_of("root_v1"));
  REQUIRE(anchor.has_value());
  CHECK_EQ(anchor->version, 1);
  CHECK(!anchor->has_basic_constraints);
  CHECK(parse_trust_anchor(der_of("root")).has_value());
}

TEST_CASE("certificate: version 2, an explicit v1 and v1 with extensions are refused") {
  CHECK_EQ(err_name("v2_leaf"), "bad_version");
  CHECK_EQ(to_string(parse_trust_anchor(der_of("v1_explicit")).error()), "bad_version");
  CHECK_EQ(to_string(parse_trust_anchor(der_of("v1_with_extensions")).error()), "bad_version");
}

TEST_CASE("certificate: the TBS signature algorithm must equal the outer one") {
  CHECK_EQ(err_name("signature_algorithm_mismatch"), "signature_algorithm_mismatch");
}

TEST_CASE("certificate: serial numbers are positive and at most 20 octets") {
  CHECK_EQ(err_name("serial_zero"), "bad_serial");
  CHECK_EQ(err_name("serial_negative"), "bad_serial");
  CHECK_EQ(err_name("serial_21_octets"), "bad_serial");
  auto twenty = p("serial_20_octets");
  REQUIRE(twenty.has_value());
  CHECK_EQ(twenty->serial.size(), 21u);
}

TEST_CASE("certificate: names must be non-empty where RFC 5280 requires") {
  CHECK_EQ(err_name("empty_issuer"), "bad_name");
  CHECK_EQ(err_name("ca_empty_subject"), "bad_name");
  CHECK(p("empty_subject_san_critical").has_value());
  CHECK_EQ(err_name("empty_subject_san_noncritical"), "bad_extension");
}

TEST_CASE("certificate: duplicate extensions are refused") {
  CHECK_EQ(err_name("duplicate_extension"), "duplicate_extension");
}

TEST_CASE("certificate: unknown critical extensions are refused, others ignored") {
  CHECK_EQ(err_name("unknown_critical_extension"), "unknown_critical_extension");
  CHECK(p("unknown_noncritical_extension").has_value());
}

TEST_CASE("certificate: the extension count limit is an error") {
  parse_limits l;
  l.max_extensions = 4; // leaf has 5
  CHECK_EQ(to_string(p("leaf", l).error()), "too_many_extensions");
  l.max_extensions = 5;
  CHECK(p("leaf", l).has_value());
}

TEST_CASE("certificate: the subjectAltName count limit is an error") {
  parse_limits l;
  l.max_general_names = 4; // leaf has 5
  CHECK_EQ(to_string(p("leaf", l).error()), "too_many_names");
  l.max_general_names = 5;
  CHECK(p("leaf", l).has_value());
}

TEST_CASE("certificate: the name-constraint subtree limit is an error") {
  parse_limits l;
  l.max_subtrees = 1; // nc_ip_permitted has 2
  CHECK_EQ(to_string(p("nc_ip_permitted", l).error()), "too_many_subtrees");
  l.max_subtrees = 2;
  CHECK(p("nc_ip_permitted", l).has_value());
}

TEST_CASE("certificate: basicConstraints with an explicit FALSE is not DER") {
  CHECK_EQ(err_name("bc_explicit_false"), "bad_extension");
  auto ca_leaf = p("leaf_ca");
  REQUIRE(ca_leaf.has_value());
  CHECK(ca_leaf->is_ca);
}

// Review P10C-5.
TEST_CASE("certificate: basicConstraints with pathLenConstraint needs cA") {
  CHECK_EQ(err_name("bc_pathlen_not_ca"), "bad_extension");
  auto ica = p("ica_pathlen0");
  REQUIRE(ica.has_value());
  CHECK_EQ(ica->max_path_length, 0u);
}

TEST_CASE("certificate: keyUsage needs a bit set, and keyCertSign needs cA") {
  CHECK_EQ(err_name("ku_empty"), "bad_extension");
  CHECK_EQ(err_name("ku_cert_sign_not_ca"), "bad_extension");
  CHECK(!p("leaf_no_ku")->has_key_usage);
}

// Review P10C-4: X.690 11.2.2, a named bit list without trailing zero bits.
TEST_CASE("certificate: keyUsage is DER, without trailing zero bits") {
  CHECK_EQ(err_name("ku_trailing_zero_bits"), "bad_bit_string");
  CHECK_EQ(err_name("ku_trailing_zero_octet"), "bad_bit_string");
  auto c = p("ku_decipher_only");
  REQUIRE(c.has_value());
  CHECK_EQ(c->key_usage,
           key_usage::digital_signature | key_usage::key_agreement | key_usage::decipher_only);
  CHECK_EQ(p("leaf")->key_usage, key_usage::digital_signature);
}

TEST_CASE("certificate: extKeyUsage purposes, and an empty one refused") {
  CHECK_EQ(err_name("eku_empty"), "bad_extension");
  CHECK_EQ(p("leaf_eku_client")->eku, eku::client_auth);
  CHECK_EQ(p("leaf_eku_any")->eku, eku::any);
  CHECK_EQ(p("leaf_eku_server_client")->eku, eku::server_auth | eku::client_auth);
  CHECK(!p("leaf_no_eku")->has_eku);
}

TEST_CASE("certificate: subjectAltName dNSName syntax and iPAddress lengths") {
  CHECK_EQ(err_name("san_underscore"), "bad_extension");
  CHECK_EQ(err_name("san_partial_wildcard"), "bad_extension");
  CHECK_EQ(err_name("san_wildcard_not_leftmost"), "bad_extension");
  CHECK_EQ(err_name("san_ip_in_dns"), "bad_extension");
  CHECK_EQ(err_name("san_bad_ip_length"), "bad_extension");
  CHECK_EQ(err_name("san_empty"), "bad_extension");
  CHECK(p("leaf_wildcards").has_value());
  CHECK(p("leaf_email_uri_only").has_value());
}

TEST_CASE("certificate: nameConstraints only in CAs, well formed") {
  CHECK_EQ(err_name("nc_in_leaf"), "bad_extension");
  CHECK_EQ(err_name("nc_leading_period"), "bad_extension");
  CHECK_EQ(err_name("nc_wildcard"), "bad_extension");
  CHECK_EQ(err_name("nc_bad_mask"), "bad_extension");
  CHECK_EQ(err_name("nc_ip_wrong_length"), "bad_extension");
  CHECK_EQ(err_name("nc_empty_permitted"), "bad_extension");
  CHECK_EQ(err_name("nc_neither"), "bad_extension");
  CHECK_EQ(err_name("nc_with_minimum"), "bad_extension");
  auto ok = p("nc_dns_permitted");
  REQUIRE(ok.has_value());
  CHECK(ok->has_name_constraints && ok->has_permitted && !ok->has_excluded);
  CHECK(p("nc_dns_noncritical").has_value());
}

TEST_CASE("certificate: key identifier extensions must not be critical") {
  CHECK_EQ(err_name("aki_critical"), "bad_extension");
  CHECK_EQ(err_name("ski_critical"), "bad_extension");
}

TEST_CASE("certificate: authorityKeyIdentifier must carry a keyIdentifier") {
  CHECK_EQ(err_name("aki_no_key_id"), "bad_extension");
}

TEST_CASE("certificate: an anchor's serial number is not checked") {
  CHECK_EQ(err_name("root_serial_zero"), "bad_serial");
  CHECK(parse_trust_anchor(der_of("root_serial_zero")).has_value());
  CHECK(parse_trust_anchor(der_of("serial_negative")).has_value());
}

TEST_CASE("certificate: authorityInfoAccess is checked for structure") {
  CHECK(p("aia_ok").has_value());
  CHECK(!p("aia_malformed").has_value());
  CHECK_EQ(err_name("aia_critical"), "bad_extension");
}

TEST_CASE("certificate: validity times in their RFC 5280 forms") {
  CHECK_EQ(p("time_utc_2049")->not_after, vtr::x509::der::days_from_civil(2050, 1, 1) * 86400 - 1);
  CHECK_EQ(p("time_generalized_2050")->not_after,
           vtr::x509::der::days_from_civil(2050, 1, 1) * 86400);
  CHECK_EQ(p("time_generalized_before_2050")->not_after,
           vtr::x509::der::days_from_civil(2030, 1, 1) * 86400);
  CHECK(p("time_feb29_2028").has_value());
  CHECK_EQ(err_name("time_feb29_2027"), "bad_time");
  CHECK_EQ(err_name("time_fraction"), "bad_time");
  CHECK_EQ(err_name("time_offset"), "bad_time");
  CHECK_EQ(err_name("time_no_seconds"), "bad_time");
  CHECK_EQ(err_name("time_hour_24"), "bad_time");
}

TEST_CASE("certificate: ECDSA signatures convert to r || s") {
  auto c = p("leaf");
  REQUIRE(c.has_value());
  std::byte rs[64];
  REQUIRE(decode_ecdsa_signature(c->signature, rs).has_value());
  // A hand-made signature: r = 1, s = 0x80 (with its sign octet).
  const std::byte sig[] = {std::byte{0x30}, std::byte{0x07}, std::byte{0x02},
                           std::byte{0x01}, std::byte{0x01}, std::byte{0x02},
                           std::byte{0x02}, std::byte{0x00}, std::byte{0x80}};
  REQUIRE(decode_ecdsa_signature(sig, rs).has_value());
  CHECK(rs[31] == std::byte{1} && rs[30] == std::byte{0});
  CHECK(rs[63] == std::byte{0x80} && rs[62] == std::byte{0});
  // Zero and negative values, and values too long, are refused.
  const std::byte zero[] = {std::byte{0x30}, std::byte{0x06}, std::byte{0x02}, std::byte{0x01},
                            std::byte{0x00}, std::byte{0x02}, std::byte{0x01}, std::byte{0x01}};
  CHECK(!decode_ecdsa_signature(zero, rs).has_value());
  const std::byte negative[] = {std::byte{0x30}, std::byte{0x06}, std::byte{0x02}, std::byte{0x01},
                                std::byte{0x81}, std::byte{0x02}, std::byte{0x01}, std::byte{0x01}};
  CHECK(!decode_ecdsa_signature(negative, rs).has_value());
  // r = 0x0100 does not fit one octet; an empty or odd output is refused.
  const std::byte wide[] = {std::byte{0x30}, std::byte{0x07}, std::byte{0x02},
                            std::byte{0x02}, std::byte{0x01}, std::byte{0x00},
                            std::byte{0x02}, std::byte{0x01}, std::byte{0x01}};
  std::byte small[2];
  CHECK(!decode_ecdsa_signature(wide, small).has_value());
  CHECK(decode_ecdsa_signature(sig, small).has_value());
  CHECK(!decode_ecdsa_signature(sig, std::span(rs).first(0)).has_value());
  CHECK(!decode_ecdsa_signature(sig, std::span(rs).first(3)).has_value());
}

// --- Behaviours from other implementations' suites (surveys/x509.md) --------------------

TEST_CASE("certificate: an Extension's critical field encoded as FALSE is not DER (survey 9)") {
  CHECK_EQ(err_name("ext_critical_false"), "bad_extension");
  CHECK(p("leaf").has_value());
}

TEST_CASE("certificate: the signatureValue BIT STRING has no unused bits (survey 13)") {
  CHECK_EQ(err_name("signature_unused_bits"), "bad_bit_string");
}

TEST_CASE("certificate: RDNs are non-empty SETs of one type and one value (survey 15)") {
  CHECK_EQ(err_name("name_empty_rdn"), "bad_name");
  CHECK_EQ(err_name("name_rdn_not_set"), "unexpected_tag");
  CHECK_EQ(err_name("name_atv_short"), "truncated");
  CHECK_EQ(err_name("name_atv_long"), "trailing_data");
}

TEST_CASE("certificate: name attribute values are valid for their string type (survey 16)") {
  for (const char* bad :
       {"name_printable_bad", "name_utf8_bad", "name_utf8_overlong", "name_utf8_surrogate",
        "name_utf8_above_max", "name_utf8_truncated", "name_bmp_odd", "name_bmp_surrogate",
        "name_universal_bad_length", "name_universal_above_max", "name_ia5_bad",
        "name_numeric_bad", "name_visible_bad", "issuer_bad_printable", "san_dir_bad_utf8"}) {
    const auto got = err_name(bad);
    if (got != "bad_string")
      std::printf("  %s: %.*s\n", bad, static_cast<int>(got.size()), got.data());
    CHECK_EQ(got, "bad_string");
  }
  // '*' and '&' in a PrintableString are accepted (certificates in service carry them);
  // TeletexString is not interpreted.
  for (const char* good : {"name_printable_star_amp", "name_utf8_ok", "name_bmp_ok",
                           "name_universal_ok", "name_numeric_ok", "name_teletex"}) {
    const auto got = err_name(good);
    if (got != "ok")
      std::printf("  %s: %.*s\n", good, static_cast<int>(got.size()), got.data());
    CHECK_EQ(got, "ok");
  }
}

TEST_CASE("certificate: versions past v3 are refused (survey 24)") {
  CHECK_EQ(err_name("version_4"), "bad_version");
  CHECK_EQ(err_name("version_huge"), "bad_version");
  CHECK_EQ(err_name("version_negative"), "bad_version");
}

TEST_CASE("certificate: unique identifiers are ignored in v3 and refused in v1 (survey 26)") {
  CHECK(p("unique_ids_v3").has_value());
  CHECK(p("unique_id_subject_only").has_value());
  CHECK_EQ(err_name("unique_ids_reversed"), "trailing_data");
  CHECK_EQ(err_name("unique_id_constructed"), "trailing_data");
  CHECK_EQ(err_name("unique_id_bad_bits"), "bad_bit_string");
  CHECK_EQ(to_string(parse_trust_anchor(der_of("unique_ids_v1")).error()), "bad_version");
}

TEST_CASE("certificate: no extensions field parses; an empty one is refused (survey 36)") {
  auto c = p("v3_no_extensions");
  REQUIRE(c.has_value());
  CHECK_EQ(c->version, 3);
  CHECK(!c->has_san && !c->has_key_usage && !c->has_basic_constraints);
  CHECK_EQ(err_name("extensions_empty"), "bad_extension");
}

TEST_CASE("certificate: data after an extension structure is refused (survey 37)") {
  for (const char* name :
       {"extensions_trailing", "extension_entry_trailing", "ext_trailing_ku", "ext_trailing_eku",
        "ext_trailing_san", "ext_trailing_ski", "ext_trailing_aki", "ext_trailing_bc",
        "ext_trailing_aia", "ext_trailing_nc", "bc_unconsumed"}) {
    const auto got = err_name(name);
    if (got != "trailing_data")
      std::printf("  %s: %.*s\n", name, static_cast<int>(got.size()), got.data());
    CHECK_EQ(got, "trailing_data");
  }
}

TEST_CASE("certificate: pathLenConstraint past 255, past 64 bits and negative (survey 41)") {
  CHECK_EQ(p("ica_pathlen_255")->max_path_length, 255u);
  CHECK_EQ(p("ica_pathlen_256")->max_path_length, 256u);
  // INTEGER (0..MAX): a value past 64 bits is legal and no limit in practice.
  CHECK_EQ(p("ica_pathlen_huge")->max_path_length, certificate::no_path_limit - 1);
  CHECK_EQ(err_name("ica_pathlen_negative"), "bad_integer");
}

TEST_CASE("certificate: SHA-1 and MD5 signature algorithms parse as unsupported (survey 74)") {
  for (const char* name : {"leaf_ecdsa_sha1", "ica_ecdsa_sha1", "leaf_rsa_sha1", "leaf_rsa_md5"}) {
    auto c = p(name);
    REQUIRE(c.has_value());
    CHECK(c->sig_alg == signature_algorithm::unsupported);
  }
}

TEST_CASE("certificate: RSA moduli over 4096 bits are unsupported (survey 77)") {
  CHECK(p("key_rsa4096")->key.algorithm == key_algorithm::rsa);
  CHECK(p("key_rsa4104")->key.algorithm == key_algorithm::unsupported);
  CHECK(p("key_rsa8192")->key.algorithm == key_algorithm::unsupported);
}

TEST_CASE("certificate: NULL parameters only where the algorithm has them (survey 83)") {
  CHECK_EQ(err_name("sig_ecdsa_null_params"), "bad_algorithm_parameters");
  CHECK_EQ(err_name("sig_ed25519_null_params"), "bad_algorithm_parameters");
  CHECK_EQ(err_name("key_rsa_no_null"), "bad_algorithm_parameters");
}

TEST_CASE("certificate: RSASSA-PSS hash parameters (survey 85)") {
  // The SHA-1 default hash, and an MGF1 hash other than the hash: unsupported.
  CHECK(p("leaf_pss_no_hash")->sig_alg == signature_algorithm::unsupported);
  CHECK(p("leaf_pss_mgf_mismatch")->sig_alg == signature_algorithm::unsupported);
  // Hash AlgorithmIdentifiers with NULL parameters, as with none (RFC 4055 2.1).
  CHECK(p("leaf_pss_hash_null")->sig_alg == signature_algorithm::rsa_pss_sha256);
  CHECK(p("leaf_pss256")->sig_alg == signature_algorithm::rsa_pss_sha256);
}

TEST_CASE("certificate: a NUL or control character in a dNSName is refused (survey 98)") {
  CHECK_EQ(err_name("san_nul"), "bad_extension");
  CHECK_EQ(err_name("san_control"), "bad_extension");
}

TEST_CASE("certificate: every error maps to a TLS alert") {
  CHECK(to_alert(error::expired) == alert::certificate_expired);
  CHECK(to_alert(error::unknown_issuer) == alert::unknown_ca);
  CHECK(to_alert(error::bad_signature) == alert::bad_certificate);
  CHECK(to_alert(error::unsupported_public_key) == alert::unsupported_certificate);
  CHECK(to_alert(error::bad_length) == alert::decode_error);
  for (int e = 0; e <= static_cast<int>(error::bad_reference_identity); ++e)
    CHECK(to_string(static_cast<error>(e)) != "?");
}
