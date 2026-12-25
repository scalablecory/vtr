// Memory that Windows does not page out while sound plays (decision 0254 item 6): the audio
// thread must not wait for a disk.
#pragma once
#include "windows.hpp"

#include <cstddef>

namespace vtr::audio_effect::windows {
// Locks these pages and returns why Windows did not, or 0. A process may lock about as much
// as its smallest working set, which begins at 200 KB, less than this DLL: that size is
// raised where it is in the way, and stays so.
[[nodiscard]] DWORD lock_pages(void* at, std::size_t bytes) noexcept;

// Pages of their own for one object of `bytes` with an alignment of up to a page.
class locked_pages {
public:
  locked_pages() = default;
  explicit locked_pages(std::size_t bytes) noexcept
      : at_(VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)),
        error_(at_ == nullptr ? ERROR_SUCCESS : lock_pages(at_, bytes)) {}
  locked_pages(locked_pages&& from) noexcept
      : at_(std::exchange(from.at_, nullptr)), error_(from.error_) {}
  locked_pages& operator=(locked_pages&& from) noexcept {
    std::swap(at_, from.at_);
    std::swap(error_, from.error_);
    return *this;
  }
  ~locked_pages() {
    if (at_ != nullptr)
      VirtualFree(at_, 0, MEM_RELEASE); // which unlocks them too
  }
  [[nodiscard]] void* at() const noexcept { return at_; } // null when there was no memory
  // Why Windows did not lock them, or 0: they can be used either way.
  [[nodiscard]] DWORD lock_error() const noexcept { return error_; }

private:
  void* at_ = nullptr;
  DWORD error_ = ERROR_SUCCESS;
};

// The code and data of this DLL, locked while at least one of these is alive: templates put the
// code of an effect all over it, so all of it is taken.
class locked_code {
public:
  locked_code() noexcept;
  ~locked_code();
  locked_code(const locked_code&) = delete;
  // Why Windows did not lock them all, or 0. What it did lock stays so.
  [[nodiscard]] static DWORD lock_error() noexcept;
};
} // namespace vtr::audio_effect::windows
