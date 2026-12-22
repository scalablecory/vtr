// What a program linked with the shim may ask of it. The C allocation functions themselves are
// declared where they always are, in <stdlib.h> and <malloc.h>.
#pragma once

#include <vtr/gheap/system_heap.hpp>

namespace vtr::malloc_shim {

// The heap behind malloc.
[[nodiscard]] gheap::system_heap_stats stats() noexcept;
// Whether `block` lies in memory of that heap: false for one the C library's own malloc gave
// out. Any thread, any address.
[[nodiscard]] bool owns(const void* block) noexcept;

} // namespace vtr::malloc_shim
