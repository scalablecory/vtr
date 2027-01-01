// `new` for a hosted program that ends when memory is out (decision 0295), as vtr's own
// allocators do: "out of memory: operator new, 4096 bytes", and no std::bad_alloc, which
// somebody could catch. Include it in ONE file of a program, the one with its main:
//
//   #include <vtr/allocators/new_or_crash.hpp>
//   int main() { ... }
//
// It defines the program's operator new and delete over the C library's malloc, which the
// standard library's own do too. `new (std::nothrow)`, `new[]` and the forms with a size end in
// these. In a library it has no place: what `new` does is the program's choice, and a second
// file with it does not link. An image has no operator new. Under AddressSanitizer and
// ThreadSanitizer it defines nothing: theirs ends the program too, with a report.
#pragma once

#if !__STDC_HOSTED__
#error "vtr/allocators/new_or_crash.hpp: an image has no operator new"
#endif

#include <cstddef>
#include <cstdlib>
#include <new>
#include <vtr/core/out_of_memory.hpp>

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define VTR_NEW_IS_THE_SANITIZERS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define VTR_NEW_IS_THE_SANITIZERS 1
#endif
#endif

#ifndef VTR_NEW_IS_THE_SANITIZERS
// NOLINTBEGIN(misc-definitions-in-headers): one file of a program includes this
// NOLINTBEGIN(cppcoreguidelines-no-malloc): this is what the program's `new` is made of
void* operator new(std::size_t bytes) {
  if (void* const made = std::malloc(bytes != 0 ? bytes : 1)) [[likely]]
    return made;
  vtr::out_of_memory("operator new", bytes);
}

void* operator new(std::size_t bytes, std::align_val_t alignment) {
  const auto align = static_cast<std::size_t>(alignment);
#ifdef _WIN32
  void* const made = ::_aligned_malloc(bytes != 0 ? bytes : 1, align);
#else
  // aligned_alloc takes a multiple of the alignment; one too large to round up is refused.
  const std::size_t rounded = (bytes + align - 1) & ~(align - 1);
  void* const made =
      rounded < bytes ? nullptr : std::aligned_alloc(align, rounded != 0 ? rounded : align);
#endif
  if (made != nullptr) [[likely]]
    return made;
  vtr::out_of_memory("operator new", bytes);
}

void operator delete(void* made) noexcept { std::free(made); }
void operator delete(void* made, std::size_t) noexcept { std::free(made); }

void operator delete(void* made, std::align_val_t) noexcept {
#ifdef _WIN32
  ::_aligned_free(made);
#else
  std::free(made);
#endif
}
void operator delete(void* made, std::size_t, std::align_val_t alignment) noexcept {
  ::operator delete(made, alignment);
}
// NOLINTEND(cppcoreguidelines-no-malloc)
// NOLINTEND(misc-definitions-in-headers)
#endif
