// Refuses exactly the n-th block that a test's code asks of the default pool, so that an
// operation can be run once for each frame it takes, with that frame refused:
//
//   for (std::size_t n = 1;; ++n) {
//     ... a fresh state ...
//     vtr::refused_frames::refuse_nth refusal(n);
//     ... the operation, which may throw out_of_space ...
//     if (!refusal.refused())
//       break; // it asks for fewer than n: every one had its turn
//     ... what must hold after a refusal ...
//   }
//
// This header or refused_frames.hpp? This one when an operation takes many frames and changes
// something between them: each place gets its turn. refused_frames.hpp when only an empty
// pool matters, or the pool's own handling of its last pages does.
//
// Every request to alloc::default_pool counts, by a coroutine's call, a spawn or an allocator
// over the pool; one that an own allocator serves does not (coro/testing/counting_frames.hpp
// refuses those). A compiler that elides a frame asks for none, so the turns differ between
// compilers.
//
// The program is a `vtr_test(... REFUSES_NTH)`: the pool asks this header only when built so,
// and the helper builds the libraries that the test links the same way. One source file of
// the program includes this header. One thread allocates while a refusal is set.
#pragma once

#include <cstddef>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>

#ifndef VTR_ALLOC_TEST_REFUSES
#error "testing/refuse_nth.hpp: register the test with vtr_test(... REFUSES_NTH)"
#endif

namespace vtr::refused_frames {

class refuse_nth;
// The one set now, or null: the pool serves every request.
inline refuse_nth* set_refusal = nullptr;

// While it lives, the pool refuses its n-th request from here on (from 1), and with a `count`
// the ones after it too: `every_later` for a pool that stays empty. One at a time.
class refuse_nth {
public:
  static constexpr std::size_t every_later = static_cast<std::size_t>(-1);
  explicit refuse_nth(std::size_t which, std::size_t count = 1) noexcept
      : before_(which - 1), left_(count) {
    VTR_ASSERT(which != 0 && set_refusal == nullptr);
    set_refusal = this;
  }
  refuse_nth(const refuse_nth&) = delete;
  refuse_nth& operator=(const refuse_nth&) = delete;
  ~refuse_nth() { set_refusal = nullptr; }

  // How many requests were refused.
  [[nodiscard]] std::size_t refused() const noexcept { return refused_; }
  // Counts one request, and whether it is refused. For the pool only.
  bool refuses() noexcept {
    if (before_ != 0) {
      --before_;
      return false;
    }
    if (left_ == 0)
      return false;
    --left_;
    ++refused_;
    return true;
  }

private:
  std::size_t before_;      // requests still served first
  std::size_t left_;        // requests still to refuse after those
  std::size_t refused_ = 0; // requests refused so far
};

} // namespace vtr::refused_frames

// The pool's question (pool.hpp).
bool vtr::alloc::test_refuses() noexcept {
  auto* set = refused_frames::set_refusal;
  return set != nullptr && set->refuses();
}
