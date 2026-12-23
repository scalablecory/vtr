// bcrypt_source over BCryptGenRandom.
#include <vtr/random/bcrypt.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <bcrypt.h>

namespace vtr::random {

bool bcrypt_source::fill(std::span<std::byte> out) noexcept {
  // No call for no bytes: Windows refuses a null buffer even then.
  while (!out.empty()) {
    const std::size_t size = detail::next_request(out.size());
    if (::BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(out.data()), static_cast<ULONG>(size),
                          BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
      return false;
    out = out.subspan(size);
  }
  return true;
}

} // namespace vtr::random
