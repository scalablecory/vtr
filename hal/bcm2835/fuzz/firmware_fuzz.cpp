// A hostile firmware or board, for the decoders of phase 13f: the input's first word is a
// board revision code (decoded, its names and the composition check looked up), its second
// a throttling word; the rest is a property-channel answer to a framebuffer request, parsed
// by parse_framebuffer under a request taken from the input's first bytes. Nothing may read
// outside the buffer; an accepted framebuffer must satisfy every check the parser promises.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <vtr/bcm2835/framebuffer.hpp>
#include <vtr/bcm2835/revision.hpp>

using namespace vtr::bcm2835;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::vector<std::uint32_t> words(size / 4);
  if (!words.empty())
    std::memcpy(words.data(), data, words.size() * 4);
  if (words.size() < 2)
    return 0;
  const board_revision r = decode_revision(words[0]);
  if (board_name(r.type).empty() || soc_name(r.soc).empty())
    std::abort();
  (void)board_compatible(r.type);
  (void)soc_compatible(r.soc);
  (void)soc_core_part(r.soc);
  if (check_board(r, board_type::pi3_b, soc::bcm2837) == board_match::same_board &&
      (r.type != board_type::pi3_b || r.soc != soc::bcm2837))
    std::abort();
  const throttle_state t{words[1]};
  if (t.occurred() > 0xf)
    std::abort();
  // The request: the size from the low bits of word 0 (so a seed can match its answer).
  fb_request q;
  q.width = 1 + (words[0] & 0x3ff);
  q.height = 1 + ((words[0] >> 10) & 0x3ff);
  q.depth = 8u * (1 + ((words[0] >> 20) & 3));
  q.order = static_cast<pixel_order>((words[0] >> 22) & 1);
  const std::span<const std::uint32_t> answer = std::span<const std::uint32_t>(words).subspan(2);
  const fb_window window{.arm_memory_end = 0x3c000000, .peripherals = 0x3f000000};
  const auto i = parse_framebuffer(answer, q, window);
  if (i) {
    const std::uint64_t line = std::uint64_t{i->virtual_width} * (i->depth / 8);
    if (i->width != q.width || i->height != q.height || i->depth != q.depth || i->pitch < line ||
        std::uint64_t{i->pitch} * i->virtual_height > i->size || i->phys < window.arm_memory_end ||
        i->phys + i->size > window.peripherals || i->size == 0 || i->phys % q.alignment != 0)
      std::abort();
    // The last pixel's offset lies inside the buffer.
    if (i->offset(i->virtual_width - 1, i->virtual_height - 1) + i->depth / 8 > i->size)
      std::abort();
  }
  return 0;
}
