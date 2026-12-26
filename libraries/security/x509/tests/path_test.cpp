// Path validation (RFC 5280 6.1, this profile's subset) over the generated certificates:
// chain building, validity, basicConstraints, keyUsage, extKeyUsage, key identifiers,
// pathLenConstraint, name constraints, the search bounds and signature verification.
// Signature checks go through vtr::crypto (x509-crypto's verifier, cross-checked with
// OpenSSL's libcrypto when it is found) where a case is about signatures, and through an
// accept-everything verifier where a case is about the path logic.
#include "support.hpp"
#include <array>
#include <initializer_list>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/path.hpp>

using namespace vtr::x509;
using namespace vtr::x509::testing;

namespace {

using names = std::initializer_list<const char*>;

struct outcome {
  std::string what; // "ok" or the error's name
  verified_path<8> path;
};

template <class V>
outcome run_with(V& v, names peer, names anchors, std::string_view host = "example.com",
                 der::seconds t = now, const verify_options& o = {}) {
  std::vector<bytes> chain;
  for (const char* n : peer)
    chain.push_back(der_of(n));
  std::vector<certificate> store;
  for (const char* n : anchors) {
    auto a = parse_trust_anchor(der_of(n));
    REQUIRE(a.has_value());
    store.push_back(*a);
  }
  auto id = host.empty() ? reference_identity::none() : *reference_identity::from_host(host);
  auto r = verify_chain<8>(chain, store, t, id, v, o);
  if (!r)
    return {std::string(to_string(r.error())), {}};
  return {"ok", *r};
}

std::string run(names peer, names anchors, std::string_view host = "example.com",
                der::seconds t = now, const verify_options& o = {}) {
  accept_all v;
  return run_with(v, peer, anchors, host, t, o).what;
}

// Real signatures: vtr::crypto's verifier, cross-checked with OpenSSL when it is there.
std::string real(names peer, names anchors, std::string_view host = "example.com") {
  checked_verifier v;
  auto what = run_with(v, peer, anchors, host).what;
  CHECK_EQ(v.disagreements, 0u);
  return what;
}

der::seconds day(int y, unsigned m, unsigned d) { return der::days_from_civil(y, m, d) * 86400; }

} // namespace

TEST_CASE("path: a leaf through an intermediate to the root, with real signatures") {
  checked_verifier v;
  auto r = run_with(v, {"leaf", "ica"}, {"root384", "root"});
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.length, 2u);
  CHECK_EQ(r.path.peer_index[0], 0);
  CHECK_EQ(r.path.peer_index[1], 1);
  CHECK_EQ(r.path.anchor, 1u);
  CHECK_EQ(v.calls, 2u);
  CHECK_EQ(v.accepted, 2u);
  CHECK_EQ(v.disagreements, 0u);
}

TEST_CASE("path: every signature algorithm of the profile verifies") {
  CHECK_EQ(real({"leaf384"}, {"root384"}), "ok");
  CHECK_EQ(real({"leaf_rsa256"}, {"root_rsa"}), "ok");
  CHECK_EQ(real({"leaf_rsa384"}, {"root_rsa"}), "ok");
  CHECK_EQ(real({"leaf_rsa512"}, {"root_rsa"}), "ok");
  CHECK_EQ(real({"leaf_pss256"}, {"root_rsa"}), "ok");
  CHECK_EQ(real({"leaf_pss384"}, {"root_rsa"}), "ok");
  CHECK_EQ(real({"leaf_pss512"}, {"root_rsa"}), "ok");
  CHECK_EQ(real({"leaf_ed25519"}, {"root_ed25519"}), "ok");
  CHECK_EQ(real({"leaf_rsa_key", "ica"}, {"root"}), "ok");
}

TEST_CASE("path: a wrong signature is bad_signature") {
  CHECK_EQ(real({"leaf_wrong_signer", "ica"}, {"root"}), "bad_signature");
  CHECK_EQ(real({"leaf", "ica_wrong_key"}, {"root"}), "bad_signature");
  reject_all v;
  CHECK_EQ(run_with(v, {"leaf", "ica"}, {"root"}).what, "bad_signature");
}

TEST_CASE("path: a key that cannot make the signature's algorithm is bad_signature") {
  // An RSA-signed leaf under an EC root of the same name: refused before the verifier.
  auto root = parse_trust_anchor(der_of("root_rsa"));
  REQUIRE(root.has_value());
  root->key = parse(der_of("root"))->key;
  accept_all v;
  const bytes chain[] = {der_of("leaf_rsa256")};
  auto r = verify_chain<8>(chain, std::span(&*root, 1), now, reference_identity::none(), v);
  CHECK(!r.has_value() && r.error() == error::bad_signature);
  CHECK_EQ(v.calls, 0u);
  CHECK_EQ(compatible(signature_algorithm::rsa_pkcs1_sha256, key_algorithm::ec_p256), false);
  CHECK_EQ(compatible(signature_algorithm::ecdsa_sha256, key_algorithm::rsa), false);
  CHECK_EQ(compatible(signature_algorithm::ed25519, key_algorithm::ec_p256), false);
  CHECK_EQ(compatible(signature_algorithm::ecdsa_sha384, key_algorithm::ec_p256), true);
  CHECK_EQ(compatible(signature_algorithm::rsa_pss_sha512, key_algorithm::rsa), true);
  CHECK_EQ(compatible(signature_algorithm::unsupported, key_algorithm::rsa), false);
}

TEST_CASE("path: intermediates in any order, with extras") {
  CHECK_EQ(real({"leaf", "ica2", "root384", "ica"}, {"root"}), "ok");
  accept_all v;
  auto r = run_with(v, {"leaf", "root384", "ica"}, {"root"});
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.length, 2u);
  CHECK_EQ(r.path.peer_index[1], 2);
  CHECK_EQ(real({"leaf2", "ica", "ica2"}, {"root"}), "ok");
}

TEST_CASE("path: a missing intermediate or anchor is unknown_issuer") {
  CHECK_EQ(run({"leaf"}, {"root"}), "unknown_issuer");
  CHECK_EQ(run({"leaf", "ica"}, {"root384"}), "unknown_issuer");
  CHECK_EQ(run({"leaf", "ica"}, {}), "unknown_issuer");
  // A root the peer sends is not trusted for being sent.
  CHECK_EQ(run({"leaf", "ica", "root"}, {}), "unknown_issuer");
}

TEST_CASE("path: an empty chain is refused") {
  accept_all v;
  std::vector<certificate> store;
  auto r = verify_chain<8>(std::span<const bytes>{}, store, now, reference_identity::none(), v);
  CHECK(!r.has_value());
}

TEST_CASE("path: the leaf's validity period, inclusive at both ends") {
  CHECK_EQ(run({"leaf_expired", "ica"}, {"root"}), "expired");
  CHECK_EQ(run({"leaf_not_yet_valid", "ica"}, {"root"}), "not_yet_valid");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", day(2025, 6, 1)), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", day(2025, 6, 1) - 1), "not_yet_valid");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", day(2029, 6, 1)), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", day(2029, 6, 1) + 1), "expired");
}

TEST_CASE("path: the validity of intermediates and anchors") {
  CHECK_EQ(run({"leaf", "ica_expired"}, {"root"}), "expired");
  CHECK_EQ(run({"leaf", "ica_not_yet_valid"}, {"root"}), "not_yet_valid");
  CHECK_EQ(run({"leaf", "ica"}, {"root_expired"}), "expired");
}

TEST_CASE("path: a failed candidate does not hide another path") {
  CHECK_EQ(real({"leaf", "ica_expired", "ica"}, {"root"}), "ok");
  CHECK_EQ(real({"leaf", "ica_wrong_key", "ica"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root_expired", "root"}), "ok");
}

TEST_CASE("path: the error reported is the deepest attempt's") {
  // leaf -> ica_ku_no_cert_sign fails at depth 1 (key_usage); leaf -> ica -> root_expired
  // fails at depth 2 (expired), which is the one reported.
  CHECK_EQ(run({"leaf", "ica_ku_no_cert_sign", "ica"}, {"root_expired"}), "expired");
  CHECK_EQ(run({"leaf", "ica", "ica_ku_no_cert_sign"}, {"root_expired"}), "expired");
}

TEST_CASE("path: an error says which certificate it is about, as the peer sent them") {
  constexpr std::size_t unset = 99;
  // The error and the number, "-" when it was not written.
  const auto failed = [](names peer, names anchors, const verify_options& o = {},
                         std::string_view host = "") {
    std::vector<bytes> chain;
    for (const char* n : peer)
      chain.push_back(der_of(n));
    std::vector<certificate> store;
    for (const char* n : anchors)
      store.push_back(*parse_trust_anchor(der_of(n)));
    const auto id =
        host.empty() ? reference_identity::none() : *reference_identity::from_host(host);
    checked_verifier v;
    std::size_t at = unset;
    const auto r = verify_chain<8>(chain, store, now, id, v, o, &at);
    return (r ? "ok" : std::string(to_string(r.error()))) + " " + std::to_string(at);
  };
  // About the server's own: its name, its form, and that nobody above it was sent.
  CHECK_EQ(failed({"leaf", "ica"}, {"root"}, {}, "other.org"), "host_mismatch 0");
  CHECK_EQ(failed({"v1_leaf", "ica"}, {"root"}), "bad_version 0");
  CHECK_EQ(failed({"leaf"}, {"root"}), "unknown_issuer 0");
  CHECK_EQ(failed({}, {"root"}), "truncated 0");
  // About one between, wherever it stands among the others.
  CHECK_EQ(failed({"leaf", "ica_expired"}, {"root"}), "expired 1");
  CHECK_EQ(failed({"leaf", "root_ed25519", "ica_expired"}, {"root"}), "expired 2");
  CHECK_EQ(failed({"leaf", "root_ed25519", "ica"}, {"root384"}), "unknown_issuer 2");
  verify_options none_between;
  none_between.max_intermediates = 0;
  CHECK_EQ(failed({"leaf", "ica"}, {"root"}, none_between), "chain_too_long 1");
  // About an anchor: one past the last that was sent.
  CHECK_EQ(failed({"leaf", "ica"}, {"root_expired"}), "expired 2");
  CHECK_EQ(failed({"leaf", "ica"}, {"root_no_bc"}), "not_a_ca 2");
  // A signature and a name are about the certificate that has them, not the one above.
  CHECK_EQ(failed({"leaf_wrong_signer", "ica"}, {"root"}), "bad_signature 0");
  CHECK_EQ(failed({"ncleaf_dns_outside", "nc_dns_permitted"}, {"root"}), "name_constraints 0");
  CHECK_EQ(failed({"nc_sub_leaf", "nc_sub_ica_outside", "nc_dns_permitted"}, {"root"}),
           "name_constraints 1");
  verify_options no_work;
  no_work.max_signature_checks = 1;
  CHECK_EQ(failed({"leaf", "ica"}, {"root"}, no_work), "search_budget 1");
  // The deepest attempt's, as the error is.
  CHECK_EQ(failed({"leaf", "ica_ku_no_cert_sign", "ica"}, {"root_expired"}), "expired 3");
}

namespace {

// The certificate with the last byte of its first `piece` replaced; its signature is then wrong.
std::vector<std::byte> changed(const char* name, bytes piece, std::byte last) {
  const bytes der = der_of(name);
  std::vector<std::byte> copy(der.begin(), der.end());
  const auto found = std::ranges::search(copy, piece);
  REQUIRE(!found.empty());
  found.back() = last;
  return copy;
}

// The error of `sent` under "root" with every signature taken, and its certificate.
std::string failed_unsigned(std::span<const bytes> sent) {
  const auto root = parse_trust_anchor(der_of("root"));
  REQUIRE(root.has_value());
  accept_all v;
  std::size_t at = 99;
  const auto r = verify_chain<8>(sent, {&*root, 1}, now, reference_identity::none(), v, {}, &at);
  return (r ? "ok" : std::string(to_string(r.error()))) + " " + std::to_string(at);
}

} // namespace

TEST_CASE("path: an issuer whose key is of no known kind is the one that the error is about") {
  // The curve of the intermediate's key becomes another one.
  constexpr auto& p256 = der::oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 3, 1, 7>;
  const auto strange = changed("ica", p256, std::byte{9});
  const bytes sent[] = {der_of("leaf"), strange};
  CHECK_EQ(failed_unsigned(sent), "unsupported_public_key 1");
}

TEST_CASE("path: a forbidden name is about the certificate that has it, under one that is fine") {
  // The names change places: ca.example.con is outside of example.com as example.org is.
  const auto text = [](std::string_view s) { return std::as_bytes(std::span(s)); };
  const auto leaf = changed("nc_sub_leaf", text("a.example.com"), std::byte{'n'});
  const auto fine = changed("nc_sub_leaf", text("a.example.com"), std::byte{'m'});
  const bytes ica = der_of("nc_sub_ica_outside"), top = der_of("nc_dns_permitted");
  std::vector<std::byte> inside(ica.begin(), ica.end());
  const auto name = std::ranges::search(inside, text("ca.example.org"));
  REQUIRE(!name.empty());
  std::ranges::copy(text("ca.example.com"), name.begin());
  const bytes good[] = {fine, inside, top}, bad[] = {leaf, inside, top};
  CHECK_EQ(failed_unsigned(good), "ok 0");
  CHECK_EQ(failed_unsigned(bad), "name_constraints 0");
}

TEST_CASE("path: matching key identifiers are tried first") {
  // leaf3 names N_ICA as its issuer: both ica_pathlen0 and the self-issued ica (whose key
  // signed it) match by name; its authorityKeyIdentifier picks the self-issued one first,
  // whatever the order sent.
  accept_all v;
  auto r = run_with(v, {"leaf3", "ica_pathlen0", "ica_self_issued"}, {"root"});
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.length, 3u);
  CHECK_EQ(r.path.peer_index[1], 2);
}

TEST_CASE("path: anchors are tried before the peer's copy of them") {
  accept_all v;
  auto r = run_with(v, {"leaf", "ica", "root"}, {"root"});
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.length, 2u);
}

TEST_CASE("path: issuers need critical basicConstraints with cA") {
  CHECK_EQ(run({"leaf", "ica_no_bc"}, {"root"}), "not_a_ca");
  CHECK_EQ(run({"leaf", "ica_not_ca"}, {"root"}), "not_a_ca");
  CHECK_EQ(run({"leaf", "ica_bc_noncritical"}, {"root"}), "not_a_ca");
  CHECK_EQ(run({"leaf", "ica"}, {"root_no_bc"}), "not_a_ca");
}

TEST_CASE("path: version 1 is accepted for anchors only") {
  CHECK_EQ(real({"leaf", "ica_under_v1_root"}, {"root_v1"}), "ok");
  // A v1 intermediate does not parse, so it is left out of the search.
  CHECK_EQ(run({"leaf", "ica_v1"}, {"root"}), "unknown_issuer");
  CHECK_EQ(run({"v1_leaf", "ica"}, {"root"}), "bad_version");
}

TEST_CASE("path: keyUsage of issuers needs keyCertSign") {
  CHECK_EQ(run({"leaf", "ica_ku_no_cert_sign"}, {"root"}), "key_usage");
  CHECK_EQ(run({"leaf", "ica_no_ku"}, {"root"}), "ok");
}

TEST_CASE("path: keyUsage of the leaf needs digitalSignature") {
  CHECK_EQ(run({"leaf_ku_no_digital_signature", "ica"}, {"root"}), "key_usage");
  CHECK_EQ(run({"leaf_no_ku", "ica"}, {"root"}), "ok");
}

TEST_CASE("path: extKeyUsage of the leaf names the purpose; absent is accepted") {
  CHECK_EQ(run({"leaf_eku_client", "ica"}, {"root"}), "extended_key_usage");
  CHECK_EQ(run({"leaf_eku_any", "ica"}, {"root"}), "extended_key_usage");
  CHECK_EQ(run({"leaf_no_eku", "ica"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf_eku_server_client", "ica"}, {"root"}), "ok");
  verify_options client;
  client.purpose = key_purpose::client_auth;
  CHECK_EQ(run({"leaf_eku_client", "ica"}, {"root"}, "example.com", now, client), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", now, client), "extended_key_usage");
}

TEST_CASE("path: extKeyUsage of issuers, if present, allows the purpose") {
  CHECK_EQ(run({"leaf", "ica_eku_client"}, {"root"}), "extended_key_usage");
  CHECK_EQ(run({"leaf", "ica_eku_server"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf", "ica_eku_any"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root_eku_client"}), "extended_key_usage");
}

TEST_CASE("path: key identifiers RFC 5280 requires") {
  CHECK_EQ(run({"leaf_no_aki", "ica"}, {"root"}), "bad_extension");
  CHECK_EQ(run({"leaf", "ica_no_ski"}, {"root"}), "bad_extension");
  CHECK_EQ(run({"leaf", "ica_no_aki"}, {"root"}), "bad_extension");
  // An anchor that is not self-issued (a cross-sign in the store) is trusted as configured.
  CHECK_EQ(run({"leaf", "ica"}, {"root_cross_no_aki"}), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root_cross"}), "ok");
}

TEST_CASE("path: an anchor with a zero serial anchors") {
  CHECK_EQ(real({"leaf", "ica"}, {"root_serial_zero"}), "ok");
}

TEST_CASE("path: the keyUsage required of the leaf is an option") {
  verify_options o;
  o.leaf_key_usage = 0;
  CHECK_EQ(run({"leaf_ku_no_digital_signature", "ica"}, {"root"}, "example.com", now, o), "ok");
  o.leaf_key_usage = key_usage::digital_signature | key_usage::key_encipherment;
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", now, o), "key_usage");
  CHECK_EQ(run({"leaf_no_ku", "ica"}, {"root"}, "example.com", now, o), "ok");
}

TEST_CASE("path: pathLenConstraint counts the intermediates below") {
  CHECK_EQ(run({"leaf2", "ica2", "ica_pathlen0"}, {"root"}), "path_length_exceeded");
  CHECK_EQ(run({"leaf2", "ica2", "ica"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf", "ica_pathlen0"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root_pathlen0"}), "path_length_exceeded");
  CHECK_EQ(run({"leaf_under_root"}, {"root_pathlen0"}), "ok");
}

TEST_CASE("path: a self-issued intermediate does not count toward pathLen") {
  checked_verifier v;
  auto r = run_with(v, {"leaf3", "ica_self_issued", "ica_pathlen0"}, {"root"});
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.length, 3u);
}

TEST_CASE("path: unsupported algorithms where they are used") {
  CHECK_EQ(run({"leaf_ecdsa_sha512", "ica"}, {"root"}), "unsupported_signature_algorithm");
  CHECK_EQ(run({"key_rsa1024", "ica"}, {"root"}), "unsupported_public_key");
  CHECK_EQ(run({"key_explicit_curve", "ica"}, {"root"}), "unsupported_public_key");
  CHECK_EQ(run({"key_compressed_point", "ica"}, {"root"}), "unsupported_public_key");
}

TEST_CASE("path: an authority whose key is too small speaks for nobody, a root as well") {
  // Its size refuses it, before any signature is looked at.
  accept_all v;
  CHECK_EQ(run_with(v, {"leaf", "ica_under_rsa1024"}, {"root_rsa1024"}).what,
           "unsupported_public_key");
  CHECK_EQ(run({"leaf_under_rsa1024", "ica_rsa1024"}, {"root"}), "unsupported_public_key");
  CHECK_EQ(run({"leaf_under_rsa1024"}, {"ica_rsa1024"}), "unsupported_public_key");
  // The rest of these chains is good: with the usual authorities in their places it passes.
  CHECK_EQ(run({"leaf_under_rsa1024", "ica"}, {"root"}), "bad_signature"); // RSA's, by an EC key
  CHECK_EQ(run({"leaf", "ica"}, {"root"}), "ok");
}

TEST_CASE("path: a CA certificate is accepted as the leaf") {
  CHECK_EQ(run({"leaf_ca", "ica"}, {"root"}), "ok");
}

TEST_CASE("path: a self-signed certificate trusted directly") {
  CHECK_EQ(real({"self_signed_leaf"}, {"self_signed_leaf"}), "ok");
  CHECK_EQ(run({"self_signed_leaf"}, {"root"}), "unknown_issuer");
}

TEST_CASE("path: an intermediate that does not parse is left out") {
  CHECK_EQ(run({"leaf", "ica_unknown_critical", "ica"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf", "ica_unknown_critical"}, {"root"}), "unknown_issuer");
  CHECK_EQ(run({"unknown_critical_extension", "ica"}, {"root"}), "unknown_critical_extension");
}

TEST_CASE("path: a const verifier is asked, and its answer counts") {
  struct answers {
    bool yes;
    bool verify(signature_algorithm, const public_key_view&, bytes, bytes) const { return yes; }
  };
  const answers yes{true}, no{false};
  CHECK_EQ(run_with(yes, {"leaf", "ica"}, {"root"}).what, "ok");
  CHECK_EQ(run_with(no, {"leaf", "ica"}, {"root"}).what, "bad_signature");
}

TEST_CASE("path: more certificates than the workspace holds") {
  accept_all v;
  std::vector<bytes> chain(9, der_of("ica"));
  chain[0] = der_of("leaf");
  std::vector<certificate> store{*parse_trust_anchor(der_of("root"))};
  auto r = verify_chain<8>(chain, store, now, reference_identity::none(), v);
  CHECK(!r.has_value() && r.error() == error::too_many_certificates);
  chain.resize(8);
  CHECK(verify_chain<8>(chain, store, now, reference_identity::none(), v).has_value());
}

TEST_CASE("path: max_intermediates bounds the path") {
  verify_options o;
  o.max_intermediates = 1;
  CHECK_EQ(run({"leaf2", "ica2", "ica"}, {"root"}, "example.com", now, o), "chain_too_long");
  o.max_intermediates = 2;
  CHECK_EQ(run({"leaf2", "ica2", "ica"}, {"root"}, "example.com", now, o), "ok");
  o.max_intermediates = 0;
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "example.com", now, o), "chain_too_long");
  CHECK_EQ(run({"leaf_under_root"}, {"root"}, "example.com", now, o), "ok");
  // A self-issued intermediate (a key rollover) is not a logical intermediate.
  // (With every signature accepted, leaf3 -> anchor also verifies: the path taken shows
  // the self-issued certificate was allowed.)
  accept_all v;
  auto r = run_with(v, {"leaf3", "ica_self_issued"}, {"ica_pathlen0"}, "example.com", now, o);
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.length, 2u);
}

TEST_CASE("path: the signature budget ends a search through a loop") {
  accept_all v;
  auto r = run_with(
      v, {"leaf_under_loop", "loop0", "loop1", "loop2", "loop0", "loop1", "loop2", "loop0"},
      {"root"});
  CHECK_EQ(r.what, "search_budget");
  CHECK_EQ(v.calls, 32u);
  verify_options o;
  o.max_signature_checks = 5;
  accept_all w;
  CHECK_EQ(
      run_with(w, {"leaf_under_loop", "loop0", "loop1", "loop2"}, {"root"}, "example.com", now, o)
          .what,
      "search_budget");
  CHECK_EQ(w.calls, 5u);
  // A loop that ends without the budget running out: no issuer reaches an anchor.
  CHECK_EQ(run({"leaf_under_loop", "loop0"}, {"root"}), "unknown_issuer");
}

TEST_CASE("path: the reference identity is checked against the leaf") {
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "www.example.com"), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "192.0.2.1"), "ok");
  CHECK_EQ(run({"leaf", "ica"}, {"root"}, "other.example.com"), "host_mismatch");
  CHECK_EQ(run({"leaf_no_san", "ica"}, {"root"}, "example.com"), "host_mismatch");
  CHECK_EQ(run({"leaf_no_san", "ica"}, {"root"}, ""), "ok");
}

TEST_CASE("path: name constraints over the leaf's names") {
  struct row {
    const char* ca;
    const char* leaf;
    const char* expect;
  };
  const row rows[] = {
      {"nc_dns_permitted", "ncleaf_ok", "ok"},
      {"nc_dns_permitted", "ncleaf_dns_outside", "name_constraints"},
      {"nc_dns_permitted", "ncleaf_dns_suffix_not_label", "name_constraints"},
      {"nc_dns_permitted", "ncleaf_wildcard", "ok"},
      {"nc_dns_permitted", "ncleaf_dns_excluded", "ok"},
      {"nc_dns_permitted", "ncleaf_ip_outside", "ok"},
      {"nc_dns_permitted", "ncleaf_email", "ok"},
      {"nc_dns_excluded", "ncleaf_ok", "ok"},
      {"nc_dns_excluded", "ncleaf_dns_excluded", "name_constraints"},
      {"nc_dns_excluded", "ncleaf_wildcard", "name_constraints"},
      {"nc_dns_excluded", "ncleaf_dns_outside", "ok"},
      {"nc_dns_noncritical", "ncleaf_dns_outside", "name_constraints"},
      {"nc_dns_noncritical", "ncleaf_ok", "ok"},
      {"nc_ip_permitted", "ncleaf_ok", "ok"},
      {"nc_ip_permitted", "ncleaf_ip_outside", "name_constraints"},
      {"nc_ip_permitted", "ncleaf_ip6_outside", "name_constraints"},
      {"nc_ip_permitted", "ncleaf_dns_outside", "ok"},
      {"nc_ip_excluded", "ncleaf_ok", "name_constraints"},
      {"nc_ip_excluded", "ncleaf_ip_outside", "ok"},
      {"nc_dn_permitted", "ncleaf_ok", "ok"},
      {"nc_dn_permitted", "ncleaf_dn_outside", "name_constraints"},
      {"nc_dn_permitted", "ncleaf_dir_san_outside", "name_constraints"},
      {"nc_email_excluded", "ncleaf_ok", "ok"},
      {"nc_email_excluded", "ncleaf_email", "unsupported_name_constraint"},
      // Review P10C-2: directoryName per RFC 5280 7.1 (excluded O=Evil, PrintableString).
      {"nc_dn_excluded", "ncleaf_ok", "ok"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_printable", "name_constraints"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_utf8", "name_constraints"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_upper", "name_constraints"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_spaces", "name_constraints"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_bmp", "name_constraints"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_nonascii", "name_constraints"}, // fails closed
      {"nc_dn_excluded", "ncleaf_dn_excluded_other", "ok"},
      {"nc_dn_excluded", "ncleaf_dn_excluded_inner", "ok"},
      {"nc_dn_excluded", "ncleaf_dir_san_excluded_upper", "name_constraints"},
      {"nc_dn_permitted", "ncleaf_dn_permitted_upper", "ok"},
      {"nc_dn_permitted", "ncleaf_dn_permitted_bmp", "ok"},
      {"nc_dn_permitted", "ncleaf_dn_excluded_nonascii", "name_constraints"},
      {"nc_dc_excluded", "ncleaf_dc_upper", "name_constraints"},
      {"nc_dc_excluded", "ncleaf_ok", "ok"},
      // Review P10C-13: a self-issued leaf is still constrained (6.1.3 b exempts only
      // self-issued intermediates).
      {"nc_dns_permitted", "ncleaf_self_issued", "name_constraints"},
  };
  for (const auto& r : rows) {
    const auto got = run({r.leaf, r.ca}, {"root"}, "");
    if (got != r.expect)
      std::printf("  %s under %s: %s, expected %s\n", r.leaf, r.ca, got.c_str(), r.expect);
    CHECK_EQ(got, r.expect);
  }
}

TEST_CASE("path: name constraints apply to intermediates below the CA") {
  CHECK_EQ(run({"nc_sub_leaf", "nc_sub_ica_outside", "nc_dns_permitted"}, {"root"}, ""),
           "name_constraints");
  CHECK_EQ(run({"nc_sub_leaf", "nc_sub_ica_outside", "nc_dns_excluded"}, {"root"}, ""), "ok");
}

// Review P10C-11: the comparisons are counted, one per subtree visited per name.
// ncleaf_ok has five names (its subject and four subjectAltNames), nc_dns_permitted one
// subtree.
TEST_CASE("path: max_name_comparisons bounds the name-constraint work") {
  verify_options o;
  o.max_name_comparisons = 5;
  CHECK_EQ(run({"ncleaf_ok", "nc_dns_permitted"}, {"root"}, "", now, o), "ok");
  o.max_name_comparisons = 4;
  accept_all v;
  CHECK_EQ(run_with(v, {"ncleaf_ok", "nc_dns_permitted"}, {"root"}, "", now, o).what,
           "search_budget");
  // Spent over the whole search: a second constrained candidate does not get a fresh one.
  // nc_ip_excluded (tried first) spends four before the excluded address fails it.
  o.max_name_comparisons = 8;
  CHECK_EQ(run({"ncleaf_ok", "nc_ip_excluded", "nc_dns_permitted"}, {"root"}, "", now, o),
           "search_budget");
  o.max_name_comparisons = 9;
  CHECK_EQ(run({"ncleaf_ok", "nc_ip_excluded", "nc_dns_permitted"}, {"root"}, "", now, o), "ok");
  CHECK(check_name_constraints(*parse(der_of("nc_dns_permitted")), *parse(der_of("ncleaf_ok")))
            .has_value());
}

TEST_CASE("path: name constraints with real signatures") {
  CHECK_EQ(real({"ncleaf_ok", "nc_ip_permitted"}, {"root"}, "192.0.2.5"), "ok");
  CHECK_EQ(real({"ncleaf_ip_outside", "nc_ip_permitted"}, {"root"}, "a.example.com"),
           "name_constraints");
}

// --- Behaviours from other implementations' suites (surveys/x509.md) --------------------

namespace {

void constraint_rows(std::initializer_list<std::array<const char*, 3>> rows) {
  for (const auto& [ca, leaf, expect] : rows) {
    const auto got = run({leaf, ca}, {"root"}, "");
    if (got != expect)
      std::printf("  %s under %s: %s, expected %s\n", leaf, ca, got.c_str(), expect);
    CHECK_EQ(got, expect);
  }
}

} // namespace

TEST_CASE("path: a critical subjectAltName beside a subject is accepted (survey 31)") {
  CHECK_EQ(real({"leaf_san_critical", "ica"}, {"root"}), "ok");
}

TEST_CASE("path: anyExtendedKeyUsage beside serverAuth on the leaf is accepted (survey 50)") {
  CHECK_EQ(run({"leaf_eku_server_any", "ica"}, {"root"}), "ok");
  CHECK_EQ(run({"leaf_eku_any", "ica"}, {"root"}), "extended_key_usage");
}

TEST_CASE("path: a critical extKeyUsage on the leaf is accepted (survey 51)") {
  CHECK_EQ(real({"leaf_eku_critical", "ica"}, {"root"}), "ok");
  verify_options o;
  o.purpose = key_purpose::client_auth;
  CHECK_EQ(run({"leaf_eku_critical", "ica"}, {"root"}, "example.com", now, o),
           "extended_key_usage");
}

TEST_CASE("path: an anchor whose extKeyUsage names serverAuth anchors (survey 54)") {
  CHECK_EQ(real({"leaf", "ica"}, {"root_eku_server"}), "ok");
  verify_options o;
  o.purpose = key_purpose::client_auth;
  CHECK_EQ(run({"leaf_eku_server_client", "ica"}, {"root_eku_server"}, "example.com", now, o),
           "extended_key_usage");
}

TEST_CASE("path: SHA-1 and MD5 signatures fail on the leaf and intermediates (survey 74)") {
  CHECK_EQ(run({"leaf_ecdsa_sha1", "ica"}, {"root"}), "unsupported_signature_algorithm");
  CHECK_EQ(run({"leaf", "ica_ecdsa_sha1"}, {"root"}), "unsupported_signature_algorithm");
  CHECK_EQ(run({"leaf_rsa_sha1"}, {"root_rsa"}), "unsupported_signature_algorithm");
  CHECK_EQ(run({"leaf_rsa_md5"}, {"root_rsa"}), "unsupported_signature_algorithm");
}

TEST_CASE("path: an anchor's own signature is not checked (survey 75)") {
  // root_sha1 is the root's name and key, self-signed with ecdsa-with-SHA1.
  REQUIRE(parse_trust_anchor(der_of("root_sha1"))->sig_alg == signature_algorithm::unsupported);
  CHECK_EQ(real({"leaf", "ica"}, {"root_sha1"}), "ok");
}

TEST_CASE("path: an RSA key over 4096 bits is unsupported where used (survey 77)") {
  CHECK_EQ(run({"key_rsa8192", "ica"}, {"root"}), "unsupported_public_key");
  CHECK_EQ(run({"key_rsa4104", "ica"}, {"root"}), "unsupported_public_key");
}

TEST_CASE("path: key identifiers are hints; a mismatched one still chains (survey 112)") {
  CHECK_EQ(real({"leaf_aki_mismatch", "ica"}, {"root"}), "ok");
}

TEST_CASE("path: a leaf in the trust store is not a pin (survey 117)") {
  // An anchor is an issuer: a leaf that is not self-signed, configured as an anchor, does
  // not validate itself; the path to the root it chains to still builds.
  CHECK_EQ(run({"leaf"}, {"leaf"}), "unknown_issuer");
  CHECK_EQ(run({"leaf", "ica"}, {"leaf"}), "unknown_issuer");
  accept_all v;
  auto r = run_with(v, {"leaf", "ica"}, {"leaf", "root"});
  CHECK_EQ(r.what, "ok");
  CHECK_EQ(r.path.anchor, 1u);
}

TEST_CASE("path: the empty dNSName constraint covers every DNS name (survey 128)") {
  constraint_rows({{"nc_dns_empty_excluded", "ncleaf_ok", "name_constraints"},
                   {"nc_dns_empty_excluded", "ncleaf_wildcard", "name_constraints"},
                   {"nc_dns_empty_excluded", "ncleaf_ip_only", "ok"},
                   {"nc_dns_empty_permitted", "ncleaf_dns_outside", "ok"},
                   {"nc_dns_empty_permitted", "ncleaf_ok", "ok"}});
}

TEST_CASE("path: a wildcard under a narrower permitted subtree is refused (survey 130)") {
  constraint_rows({{"nc_dns_permitted_host", "ncleaf_wildcard", "name_constraints"},
                   {"nc_dns_permitted_host", "ncleaf_dns_a", "ok"},
                   {"nc_dns_permitted", "ncleaf_wildcard", "ok"}});
}

TEST_CASE("path: iPAddress constraint edge cases (survey 132)") {
  constraint_rows({// Host bits in the constraint's address are masked off: 192.0.2.77/24.
                   {"nc_ip_host_bits", "ncleaf_ip_only", "ok"},
                   {"nc_ip_host_bits", "ncleaf_ip_outside", "name_constraints"},
                   // /0 permits every IPv4 address, and no IPv6 one.
                   {"nc_ip_all", "ncleaf_ip_outside", "ok"},
                   {"nc_ip_all", "ncleaf_ok", "name_constraints"},
                   // /32 is one host.
                   {"nc_ip_single", "ncleaf_ip_only", "ok"},
                   {"nc_ip_single", "ncleaf_ip_6", "name_constraints"},
                   // An IPv4-mapped IPv6 subtree does not hold IPv4 addresses.
                   {"nc_ip_mapped_excluded", "ncleaf_ip_only", "ok"}});
}

TEST_CASE("path: multi-valued RDNs in directoryName constraints (survey 134)") {
  // Permitted: one RDN {O=vtr, OU=x}.
  constraint_rows({{"nc_dn_multi_permitted", "ncleaf_dn_multi_exact", "ok"},
                   {"nc_dn_multi_permitted", "ncleaf_dn_multi_reordered", "ok"},
                   {"nc_dn_multi_permitted", "ncleaf_dn_multi_extra", "name_constraints"},
                   {"nc_dn_multi_permitted", "ncleaf_dn_multi_dupe", "name_constraints"}});
}
