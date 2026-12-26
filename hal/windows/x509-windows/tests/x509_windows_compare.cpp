// A program to run by hand, not a test: Microsoft changes the list of roots at any time. It
// compares what system_anchors makes of each root of this Windows with what Windows says of a
// copy of it, as a server's authority. The copy lies in memory, and so do the roots of the
// engine that is asked: nothing of the machine's is changed or asked, only its stores are read.
// The exit status is 1 when a root that Windows trusts is missing in our list, or the reverse.
#include "engine_in_memory.hpp"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/x509/system_anchors.hpp>

using namespace vtr;
using x509::windows::store;

namespace {

// Those that this program tells apart by what stands beside the root.
std::string marks_of(::PCCERT_CONTEXT root) {
  std::string out;
  for (const auto& [kind, word] :
       {std::pair{CERT_DISALLOWED_FILETIME_PROP_ID, "end"},
        std::pair{CERT_NOT_BEFORE_FILETIME_PROP_ID, "date"},
        std::pair{CERT_ROOT_PROGRAM_NAME_CONSTRAINTS_PROP_ID, "names"}}) {
    ::DWORD size = 0;
    if (::CertGetCertificateContextProperty(root, static_cast<::DWORD>(kind), nullptr, &size) != 0)
      out += std::string(" ") + word + (size == 0 ? " (empty)" : "");
  }
  return out.empty() ? " none" : out;
}

} // namespace

int main() try {
  const x509::certificate_list ours = x509::system_anchors();
  const store roots(::CertOpenSystemStoreW(0, L"ROOT"));
  if (roots.get() == nullptr)
    return std::puts("the store of roots does not open"), 2;
  // A certificate that was issued before every date gets all of them.
  x509::certificate old;
  old.not_before = INT64_MIN;
  const auto listed = ours.trusted().certificates_for(old);
  ::FILETIME now;
  ::GetSystemTimeAsFileTime(&now);
  std::map<std::string, int> table;
  int differ = 0, all = 0;
  for (::PCCERT_CONTEXT each = nullptr;
       (each = ::CertEnumCertificatesInStore(roots.get(), each)) != nullptr; ++all) {
    const auto der = std::as_bytes(std::span(each->pbCertEncoded, each->cbCertEncoded));
    const bool here = std::ranges::any_of(
        listed, [&](const x509::certificate& one) { return x509::der::equal(one.der, der); });
    const store copy(
        ::CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr));
    ::PCCERT_CONTEXT root = nullptr;
    if (::CertAddCertificateContextToStore(copy.get(), each, CERT_STORE_ADD_ALWAYS, &root) == 0)
      return std::puts("no copy"), 2;
    const ::DWORD faults = own_engine(copy).faults_of(root, nullptr, now);
    ::CertFreeCertificateContext(root);
    // One that is out of its dates stays in the list, and each check refuses it.
    const bool good = (faults & ~::DWORD{CERT_TRUST_IS_NOT_TIME_VALID}) == 0;
    char line[160];
    std::snprintf(line, sizeof line, "%-9s Windows %08lx, marks:%s", here ? "listed," : "left out,",
                  faults, marks_of(each).c_str());
    ++table[line];
    if (here != good) {
      char name[128] = {};
      ::CertGetNameStringA(each, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, sizeof name);
      std::printf("DIFFERENT: %s: %s\n", name, line);
      ++differ;
    }
  }
  for (const auto& [line, count] : table)
    std::printf("%4d %s\n", count, line.c_str());
  std::printf("%d roots; listed %zu, of which %zu for any date; not readable %zu; different %d\n",
              all, ours.size(), ours.certificates().size(), ours.left_out(), differ);
  return differ == 0 ? 0 : 1;
} catch (const vtr::failure& e) {
  std::printf("%s\n", e.what());
  return 2;
}
