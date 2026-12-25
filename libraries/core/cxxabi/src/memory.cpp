// Where exceptions get memory besides the slots (runtime.hpp). An archive member of its own:
// a test that defines the two functions takes their place. In an image these are weak, for a
// platform with no heap; the platforms that have one define them in their runtime.cpp.
#include <cstddef>

#include <vtr/cxxabi/runtime.hpp>

#if __STDC_HOSTED__
#include <new>

void* vtr_exception_take(std::size_t bytes) noexcept {
  return ::operator new(bytes, std::align_val_t{alignof(vtr::cxxabi::record)}, std::nothrow);
}
void vtr_exception_give(void* memory, std::size_t /*bytes*/) noexcept {
  ::operator delete(memory, std::align_val_t{alignof(vtr::cxxabi::record)});
}
#else
[[gnu::weak]] void* vtr_exception_take(std::size_t /*bytes*/) noexcept { return nullptr; }
[[gnu::weak]] void vtr_exception_give(void* /*memory*/, std::size_t /*bytes*/) noexcept {}
#endif
