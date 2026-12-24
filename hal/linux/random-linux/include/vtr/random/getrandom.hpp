// The Linux entropy source: getrandom(2) from the kernel's CSPRNG. Blocks only before the
// kernel pool is initialized (early boot); retries on EINTR and short reads.
#pragma once

#include <cerrno>
#include <cstddef>
#include <span>
#include <sys/random.h>
#include <vtr/random/entropy.hpp>

namespace vtr::random {

struct getrandom_source {
  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept {
    std::size_t done = 0;
    while (done < out.size()) {
      const ssize_t r = ::getrandom(out.data() + done, out.size() - done, 0);
      if (r < 0) {
        if (errno == EINTR)
          continue;
        return false;
      }
      done += static_cast<std::size_t>(r);
    }
    return true;
  }
};
static_assert(entropy_source<getrandom_source>);

} // namespace vtr::random
