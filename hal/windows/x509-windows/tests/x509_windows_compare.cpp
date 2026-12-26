// A program to run by hand, not a test: Microsoft changes the marks beside its roots at any
// time. It compares what system_anchors makes of the marks of each root of this Windows with
// what Windows makes of them: they are copied to a root of the tests, and Windows is asked about
// two servers under that one, issued in 2025 and in 2027. The copy lies in memory, and so do the
// roots of the engine that is asked: nothing of the machine's is changed or asked, only its
// stores are read. The exit status is 1 when the list decides otherwise than Windows does.
//
// What the marks do not show is counted apart: a root that is not for servers by its own
// certificate, that Windows distrusts, that x509 does not read, or that is for some names only,
// which the list leaves out whatever the names are. A root whose key x509 does not take, one of
// 1024 bits for example, is in the list, and x509 refuses every chain that ends at it: that is
// said, and is no difference.
#include "engine_in_memory.hpp"
#include "p256_chain.hpp"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/x509/system_anchors.hpp>

using namespace vtr;
using x509::windows::store;

namespace {

constexpr ::DWORD kinds[] = {CERT_ENHKEY_USAGE_PROP_ID,
                             CERT_ROOT_PROGRAM_CERT_POLICIES_PROP_ID,
                             CERT_ROOT_PROGRAM_NAME_CONSTRAINTS_PROP_ID,
                             CERT_DISALLOWED_FILETIME_PROP_ID,
                             CERT_ROOT_PROGRAM_CHAIN_POLICIES_PROP_ID,
                             CERT_DISALLOWED_ENHKEY_USAGE_PROP_ID,
                             CERT_NOT_BEFORE_FILETIME_PROP_ID,
                             CERT_NOT_BEFORE_ENHKEY_USAGE_PROP_ID,
                             CERT_DISALLOWED_CA_FILETIME_PROP_ID};

store in_memory() {
  return store(::CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr));
}

// Ends the program when a step of its own does not work.
void needed(bool worked, const char* what) {
  if (!worked) {
    std::printf("%s does not work here\n", what);
    std::exit(2);
  }
}

// A certificate of the tests in a store of its own.
struct own {
  store in = in_memory();
  ::PCCERT_CONTEXT cert = nullptr;
  explicit own(std::string_view pem) {
    const auto list = x509::read_pem(pem);
    needed(list.has_value(), "a certificate of the tests");
    const x509::bytes der = list->encoded()[0];
    needed(::CertAddEncodedCertificateToStore(
               in.get(), X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(der.data()),
               static_cast<::DWORD>(der.size()), CERT_STORE_ADD_ALWAYS, &cert) != 0,
           "a store in memory");
  }
  own(const own&) = delete;
  own& operator=(const own&) = delete;
  ~own() { ::CertFreeCertificateContext(cert); }
};

// Copies the marks of `from`, and returns the numbers of those that are there.
std::string copy_marks(::PCCERT_CONTEXT from, ::PCCERT_CONTEXT to) {
  std::string there;
  for (const ::DWORD kind : kinds) {
    ::DWORD size = 0;
    if (::CertGetCertificateContextProperty(from, kind, nullptr, &size) == 0)
      continue;
    std::vector<BYTE> value(size);
    needed(size == 0 || ::CertGetCertificateContextProperty(from, kind, value.data(), &size) != 0,
           "a mark");
    ::CRYPT_DATA_BLOB blob{size, value.data()};
    needed(::CertSetCertificateContextProperty(to, kind, 0, &blob) != 0, "a copy of a mark");
    there += " " + std::to_string(kind) + (size == 0 ? "(empty)" : "");
  }
  return there.empty() ? " none" : there;
}

bool has(::PCCERT_CONTEXT cert, ::DWORD kind) {
  ::DWORD size = 0;
  return ::CertGetCertificateContextProperty(cert, kind, nullptr, &size) != 0 && size != 0;
}

// Whether the certificate itself, without Windows' marks, is for servers.
bool says_servers(::PCCERT_CONTEXT cert) {
  ::DWORD size = 0;
  if (::CertGetEnhancedKeyUsage(cert, CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG, nullptr, &size) == 0)
    return ::GetLastError() == static_cast<::DWORD>(CRYPT_E_NOT_FOUND); // it says nothing
  std::vector<std::uint64_t> room(size / 8 + 1);
  const auto uses = reinterpret_cast<::CERT_ENHKEY_USAGE*>(room.data());
  if (::CertGetEnhancedKeyUsage(cert, CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG, uses, &size) == 0)
    return false;
  if (uses->cUsageIdentifier == 0)
    return ::GetLastError() == static_cast<::DWORD>(CRYPT_E_NOT_FOUND);
  return std::ranges::any_of(
      std::span(uses->rgpszUsageIdentifier, uses->cUsageIdentifier), [](std::string_view use) {
        return use == szOID_PKIX_KP_SERVER_AUTH || use == szOID_ANY_ENHANCED_KEY_USAGE;
      });
}

} // namespace

int main() try {
  const x509::certificate_list ours = x509::system_anchors();
  const x509::trusted_view view = ours.trusted();
  const store roots(::CertOpenSystemStoreW(0, L"ROOT"));
  needed(roots.get() != nullptr, "the store of roots");
  const own middle(chain_middle), of_2025(chain_server), of_2027(chain_server_of_2027);
  ::SYSTEMTIME february{};
  february.wYear = 2027;
  february.wMonth = 2;
  february.wDay = 1;
  ::FILETIME now;
  needed(::SystemTimeToFileTime(&february, &now) != 0, "a date");

  std::map<std::string, int> table;
  int differ = 0, all = 0;
  for (::PCCERT_CONTEXT each = nullptr;
       (each = ::CertEnumCertificatesInStore(roots.get(), each)) != nullptr; ++all) {
    const auto der = std::as_bytes(std::span(each->pbCertEncoded, each->cbCertEncoded));
    const own root(chain_root);
    const std::string marks = copy_marks(each, root.cert);
    const own_engine engine(root.in);
    std::string line, apart;
    const auto read = x509::parse_trust_anchor(der);
    const bool no_key = read && read->key.algorithm == x509::key_algorithm::unsupported;
    if (!read)
      apart = "not read by x509";
    else if (view.distrusts(*read))
      apart = "distrusted by Windows";
    else if (!says_servers(each))
      apart = "not for servers by its own certificate";
    else if (has(each, CERT_ROOT_PROGRAM_NAME_CONSTRAINTS_PROP_ID))
      apart = "for some names only";
    bool different = false, listed = false;
    for (const own* server : {&of_2025, &of_2027}) {
      const auto own_der =
          std::as_bytes(std::span(server->cert->pbCertEncoded, server->cert->cbCertEncoded));
      const bool here = std::ranges::any_of(
          view.certificates_for(*x509::parse(own_der)),
          [&](const x509::certificate& one) { return x509::der::equal(one.der, der); });
      listed = listed || here;
      const ::DWORD faults = engine.faults_of(server->cert, middle.in.get(), now);
      // Those that are told apart must not be in the list, whatever their marks say.
      different = different || here != (apart.empty() && faults == 0);
      char text[80];
      std::snprintf(text, sizeof text, "%s %s, Windows %08lx; ",
                    server == &of_2025 ? "of 2025" : "of 2027", here ? "good" : "refused", faults);
      line += text;
    }
    line += "marks" + marks + (apart.empty() ? "" : "; " + apart) +
            (no_key && listed ? "; left to the verifier: key too small or of another kind" : "");
    ++table[line];
    if (different) {
      char name[128] = {};
      ::CertGetNameStringA(each, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, sizeof name);
      std::printf("DIFFERENT: %s: %s\n", name, line.c_str());
      ++differ;
    }
  }
  for (const auto& [line, count] : table)
    std::printf("%4d %s\n", count, line.c_str());
  std::printf("%d roots; listed %zu, of which %zu with a date; not readable %zu; different %d\n",
              all, ours.size(), view.dated().size(), ours.left_out(), differ);
  return differ == 0 ? 0 : 1;
} catch (const vtr::failure& e) {
  std::printf("%s\n", e.what());
  return 2;
}
