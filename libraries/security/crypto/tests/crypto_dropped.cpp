// A dropped answer to "is it genuine?" draws a warning: one per VTR_CASE, which its CMake
// test expects (CMakeLists.txt); case 0 uses the answer and must compile without one.
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/ed25519.hpp>

bool answer(std::span<const std::byte> a, std::span<const std::byte> b, std::span<std::byte> out) {
#if VTR_CASE == 0
  return !out.empty() && vtr::crypto::equal(a, b);
#elif VTR_CASE == 1
  vtr::crypto::equal(a, b);
#elif VTR_CASE == 2
  vtr::crypto::ed25519::verify(a, b, a);
#elif VTR_CASE == 3
  vtr::crypto::detail::gcm_open({}, a.first<12>(), a, b, out);
#endif
  return !out.empty();
}
