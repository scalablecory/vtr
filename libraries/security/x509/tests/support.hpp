// Test support: the generated certificates (tests/certs, from tools/x509-certs/generate.py),
// the tests' validation time, and the verifiers: one that accepts every signature (for
// the path logic), one backed by OpenSSL's libcrypto (decision 0045: OpenSSL in tests
// only, as the cross-check) and the project's own (x509-crypto), cross-checked with
// OpenSSL when it is there. Hosted test code: it allocates freely.
#pragma once

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/der.hpp>

#ifndef VTR_X509_CERTS
#error "VTR_X509_CERTS (the certificates directory) is set by the test's CMake target"
#endif

namespace vtr::x509::testing {

// 2026-06-01T00:00:00Z: every generated certificate is valid then unless named otherwise.
inline constexpr der::seconds now = der::days_from_civil(2026, 6, 1) * 86400;

inline std::vector<std::byte> read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<std::byte> out(c.size());
  for (std::size_t i = 0; i < c.size(); ++i)
    out[i] = static_cast<std::byte>(c[i]);
  return out;
}

// A generated certificate's DER, by name (empty if missing: parsing it then fails).
inline const std::vector<std::byte>& cert(const std::string& name) {
  static std::vector<std::pair<std::string, std::vector<std::byte>>> cache;
  for (auto& [n, d] : cache)
    if (n == name)
      return d;
  cache.emplace_back(name, read_file(std::string(VTR_X509_CERTS) + "/" + name + ".der"));
  if (cache.back().second.empty())
    std::fprintf(stderr, "missing certificate %s\n", name.c_str());
  return cache.back().second;
}

inline bytes der_of(const std::string& name) {
  const auto& d = cert(name);
  return bytes(d.data(), d.size());
}

struct accept_all {
  std::size_t calls = 0;
  bool verify(signature_algorithm, const public_key_view&, bytes, bytes) {
    ++calls;
    return true;
  }
};

struct reject_all {
  bool verify(signature_algorithm, const public_key_view&, bytes, bytes) { return false; }
};

inline std::string base64(bytes in) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < in.size(); i += 3) {
    unsigned three = 0;
    for (std::size_t j = 0; j < 3; ++j)
      three = (three << 8) | (i + j < in.size() ? std::to_integer<unsigned>(in[i + j]) : 0);
    for (std::size_t j = 0; j < 4; ++j)
      out += i + j > in.size() ? '=' : digits[(three >> (18 - 6 * j)) & 63];
  }
  return out;
}

// A block as OpenSSL writes it: 64 characters a line.
inline std::string pem_block(std::string_view label, bytes der, std::string_view eol = "\n",
                             std::string_view indent = "") {
  const std::string text = base64(der);
  std::string out;
  const auto line = [&](std::string_view a, std::string_view b = "", std::string_view c = "") {
    (((out += indent) += a) += b) += c;
    out += eol;
  };
  line("-----BEGIN ", label, "-----");
  for (std::size_t i = 0; i < text.size(); i += 64)
    line(std::string_view(text).substr(i, 64));
  line("-----END ", label, "-----");
  return out;
}

} // namespace vtr::x509::testing

#if VTR_X509_HAVE_OPENSSL
// The OpenSSL 3 functions the verifier calls, declared here: the library is linked
// (libcrypto.so.3), its headers may be absent. These signatures are OpenSSL 3's stable ABI.
extern "C" {
struct evp_pkey_st;
struct evp_md_ctx_st;
struct evp_pkey_ctx_st;
struct evp_md_st;
evp_pkey_st* d2i_PUBKEY(evp_pkey_st** a, const unsigned char** pp, long length);
void EVP_PKEY_free(evp_pkey_st* pkey);
evp_md_ctx_st* EVP_MD_CTX_new();
void EVP_MD_CTX_free(evp_md_ctx_st* ctx);
const evp_md_st* EVP_sha256();
const evp_md_st* EVP_sha384();
const evp_md_st* EVP_sha512();
int EVP_DigestVerifyInit(evp_md_ctx_st* ctx, evp_pkey_ctx_st** pctx, const evp_md_st* type,
                         void* engine, evp_pkey_st* pkey);
int EVP_DigestVerify(evp_md_ctx_st* ctx, const unsigned char* sig, std::size_t siglen,
                     const unsigned char* tbs, std::size_t tbslen);
int EVP_PKEY_CTX_set_rsa_padding(evp_pkey_ctx_st* ctx, int pad_mode);
int EVP_PKEY_CTX_set_rsa_pss_saltlen(evp_pkey_ctx_st* ctx, int saltlen);
int EVP_PKEY_CTX_set_rsa_mgf1_md(evp_pkey_ctx_st* ctx, const evp_md_st* md);
}

namespace vtr::x509::testing {

inline constexpr bool have_openssl = true;

// Verifies with libcrypto from the SubjectPublicKeyInfo. Counts its calls.
struct openssl_verifier {
  std::size_t calls = 0;
  bool verify(signature_algorithm alg, const public_key_view& key, bytes message, bytes signature) {
    ++calls;
    const auto* p = reinterpret_cast<const unsigned char*>(key.spki.data());
    evp_pkey_st* pkey = d2i_PUBKEY(nullptr, &p, static_cast<long>(key.spki.size()));
    if (pkey == nullptr)
      return false;
    evp_md_ctx_st* ctx = EVP_MD_CTX_new();
    const evp_md_st* md = nullptr;
    bool pss = false;
    switch (alg) {
    case signature_algorithm::ecdsa_sha256:
    case signature_algorithm::rsa_pkcs1_sha256:
      md = EVP_sha256();
      break;
    case signature_algorithm::ecdsa_sha384:
    case signature_algorithm::rsa_pkcs1_sha384:
      md = EVP_sha384();
      break;
    case signature_algorithm::rsa_pkcs1_sha512:
      md = EVP_sha512();
      break;
    case signature_algorithm::rsa_pss_sha256:
      md = EVP_sha256();
      pss = true;
      break;
    case signature_algorithm::rsa_pss_sha384:
      md = EVP_sha384();
      pss = true;
      break;
    case signature_algorithm::rsa_pss_sha512:
      md = EVP_sha512();
      pss = true;
      break;
    case signature_algorithm::ed25519:
    case signature_algorithm::unsupported:
      break;
    }
    bool ok = false;
    evp_pkey_ctx_st* pctx = nullptr;
    if (alg != signature_algorithm::unsupported &&
        EVP_DigestVerifyInit(ctx, &pctx, md, nullptr, pkey) == 1) {
      bool params = true;
      if (pss) {
        constexpr int rsa_pkcs1_pss_padding = 6;
        constexpr int salt_is_digest = -1; // RSA_PSS_SALTLEN_DIGEST
        params = EVP_PKEY_CTX_set_rsa_padding(pctx, rsa_pkcs1_pss_padding) == 1 &&
                 EVP_PKEY_CTX_set_rsa_pss_saltlen(pctx, salt_is_digest) == 1 &&
                 EVP_PKEY_CTX_set_rsa_mgf1_md(pctx, md) == 1;
      }
      ok = params && EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(signature.data()),
                                      signature.size(),
                                      reinterpret_cast<const unsigned char*>(message.data()),
                                      message.size()) == 1;
    }
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    return ok;
  }
};

} // namespace vtr::x509::testing
#else
namespace vtr::x509::testing {
inline constexpr bool have_openssl = false;
struct openssl_verifier {
  std::size_t calls = 0;
  bool verify(signature_algorithm, const public_key_view&, bytes, bytes) { return false; }
};
} // namespace vtr::x509::testing
#endif

#if VTR_X509_HAVE_CRYPTO
#include <vtr/x509-crypto/verifier.hpp>

namespace vtr::x509::testing {

// The project's verifier (x509-crypto on vtr::crypto, review P10C-6), cross-checked with
// OpenSSL where libcrypto is found: every call asks both, and a disagreement is counted
// (the tests require none). The result is vtr::crypto's.
struct checked_verifier {
  std::size_t calls = 0;
  std::size_t accepted = 0;
  std::size_t cross_checked = 0;
  std::size_t disagreements = 0;
  bool verify(signature_algorithm alg, const public_key_view& key, bytes message, bytes signature) {
    ++calls;
    const bool ok = vtr::x509_crypto::verifier{}.verify(alg, key, message, signature);
    accepted += ok ? 1 : 0;
    // OpenSSL takes the scheme from the key, so only an algorithm the key can make is
    // compared (path validation asks about no other).
    if (have_openssl && compatible(alg, key.algorithm)) {
      openssl_verifier o;
      ++cross_checked;
      if (o.verify(alg, key, message, signature) != ok) {
        ++disagreements;
        std::fprintf(stderr, "verifier disagreement: algorithm %d, vtr::crypto %d\n",
                     static_cast<int>(alg), ok ? 1 : 0);
      }
    }
    return ok;
  }
};

} // namespace vtr::x509::testing
#endif
