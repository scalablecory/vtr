// The image's unwind tables through its linker script's symbols (image.hpp).
#include <cstddef>
#include <span>

#include <vtr/unwind/image.hpp>

namespace {

template <class Word>
vtr::unwind::section<Word> span_of(const std::byte* begin, const std::byte* end) noexcept {
  return {std::span<const std::byte>(begin, static_cast<std::size_t>(end - begin)),
          static_cast<Word>(reinterpret_cast<std::uintptr_t>(begin))};
}

} // namespace

#if defined(VTR_UNWIND_DWARF)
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
  return {.eh_frame_hdr = span_of<word>(__eh_frame_hdr_start, __eh_frame_hdr_end),
          .eh_frame = span_of<word>(__eh_frame_start, __eh_frame_end)};
}

} // namespace vtr::unwind
#elif defined(VTR_UNWIND_EHABI)
extern "C" {
// Defined by the linker script around .ARM.exidx and .ARM.extab.
[[gnu::visibility("hidden")]] extern const std::byte __exidx_start[];
[[gnu::visibility("hidden")]] extern const std::byte __exidx_end[];
[[gnu::visibility("hidden")]] extern const std::byte __extab_start[];
[[gnu::visibility("hidden")]] extern const std::byte __extab_end[];
}

namespace vtr::unwind {

ehabi::tables image_tables() noexcept {
  return {.exidx = span_of<ehabi::word>(__exidx_start, __exidx_end),
          .extab = span_of<ehabi::word>(__extab_start, __extab_end)};
}

} // namespace vtr::unwind
#endif
