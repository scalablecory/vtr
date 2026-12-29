// A dropped answer to "is it genuine?" draws a warning: one per VTR_CASE, which its CMake
// test expects (CMakeLists.txt); case 0 uses the answer and must compile without one.
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/crypto/sha2.hpp>

bool answer(std::span<const std::byte> a, std::span<const std::byte> b, std::span<std::byte> out) {
#if VTR_CASE == 0
  return !out.empty() && vtr::crypto::equal(a, b);
#elif VTR_CASE == 1
  vtr::crypto::equal(a, b);
#elif VTR_CASE == 2
  vtr::crypto::ed25519::verify(a, b, a);
#elif VTR_CASE == 3
  vtr::crypto::detail::gcm_open({}, a.first<12>(), a, b, out);
#elif VTR_CASE == 4
  vtr::crypto::hmac<vtr::crypto::sha256>::verify(a, a, b);
#endif
  return !out.empty();
}

void box(const vtr::crypto::box& mine, std::span<const std::byte> a, std::span<std::byte> out) {
#if VTR_CASE == 5
  mine.open("name", a);
#elif VTR_CASE == 6
  mine.open(out, "name", a);
#elif VTR_CASE == 7
  vtr::crypto::check_password({.typed = a, .kept = a}, vtr::crypto::argon2_cost::small_machine());
#else
  (void)mine.open(out, "name", a);
#endif
}
