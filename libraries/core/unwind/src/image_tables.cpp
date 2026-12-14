// The image's unwind tables through its linker script's symbols (image.hpp).
#include <cstddef>
#include <span>

#include <vtr/unwind/image.hpp>

extern "C" {
// Defined by the linker script around .eh_frame_hdr and .eh_frame. Hidden: a static PIE
// resolves them pc-relative, so the addresses are the loaded ones.
[[gnu::visibility("hidden")]] extern const std::byte __eh_frame_hdr_start[];
[[gnu::visibility("hidden")]] extern const std::byte __eh_frame_hdr_end[];
[[gnu::visibility("hidden")]] extern const std::byte __eh_frame_start[];
[[gnu::visibility("hidden")]] extern const std::byte __eh_frame_end[];
}

namespace vtr::unwind {

tables<native_arch::word> image_tables() noexcept {
  using word = native_arch::word;
  const auto span_of = [](const std::byte* begin, const std::byte* end) {
    return section<word>{std::span<const std::byte>(begin, static_cast<std::size_t>(end - begin)),
                         static_cast<word>(reinterpret_cast<std::uintptr_t>(begin))};
  };
  return {.eh_frame_hdr = span_of(__eh_frame_hdr_start, __eh_frame_hdr_end),
          .eh_frame = span_of(__eh_frame_start, __eh_frame_end)};
}

} // namespace vtr::unwind
