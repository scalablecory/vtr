// A dropped answer about a certificate draws a warning: one per VTR_CASE, which its CMake
// test expects (CMakeLists.txt); case 0 uses the answer and must compile without one.
#include <chrono>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509-crypto/signed_by.hpp>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/path.hpp>

using namespace vtr;

bool answer(const x509::certificate& a, const x509::certificate& b,
            const x509::reference_identity& id) {
  x509_crypto::verifier verifier;
#if VTR_CASE == 0
  return verifier.verify({}, {}, {}, {}) && x509::match_host(a, id) &&
         x509::check_name_constraints(a, b) && x509::verify_chain({}, {}, {}, id, verifier);
#elif VTR_CASE == 1
  verifier.verify({}, {}, {}, {});
#elif VTR_CASE == 2
  x509::match_host(a, id);
#elif VTR_CASE == 3
  x509::check_name_constraints(a, b);
#elif VTR_CASE == 4
  x509::verify_chain({}, {}, {}, id, verifier);
#elif VTR_CASE == 5
  x509_crypto::verify_chain_for("a.local", {}, {}, std::chrono::sys_seconds());
#elif VTR_CASE == 6
  x509_crypto::signed_by(a, "text", "signature");
#endif
  return &a == &b;
}
