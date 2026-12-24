#include <vtr/testing/reserved_addresses.hpp>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace vtr::testing {

#if defined(_WIN32)
reserved_addresses::reserved_addresses(std::size_t size) noexcept
    : base_(::VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS)), size_(size) {}
reserved_addresses::~reserved_addresses() {
  if (base_ != nullptr)
    ::VirtualFree(base_, 0, MEM_RELEASE);
}
#else
reserved_addresses::reserved_addresses(std::size_t size) noexcept
    : base_(::mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0)),
      size_(size) {
  if (base_ == MAP_FAILED)
    base_ = nullptr;
}
reserved_addresses::~reserved_addresses() {
  if (base_ != nullptr)
    ::munmap(base_, size_);
}
#endif

} // namespace vtr::testing
