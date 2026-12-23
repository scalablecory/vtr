#include <vtr/random/getrandom.hpp>

#include <Windows.h>
#include <bcrypt.h>

namespace vtr::random {
bool getrandom_source::fill(std::span<std::byte> out) noexcept {
  return ::BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(out.data()),
                           static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}
} // namespace vtr::random
