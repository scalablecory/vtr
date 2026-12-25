// Untrusted media: a place with any bytes in it. The first byte of the input picks the medium,
// the version and whether the checksums are put right first, without which almost no input
// gets past them. Then:
// - nothing is written for a place that is refused, by load() or by save();
// - what load() returns is in one of the copies, byte for byte;
// - after claim() the place is empty, and after a save it has that value.
#include "../tests/fixture.hpp"

#include <vtr/core/crc32.hpp>
#include <vtr/core/endian.hpp>

using namespace vtr;
using namespace kept_tests;

namespace {

using value_type = std::array<std::uint32_t, 3>;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

// The copy's checksum, and those of the marks where a copy of its size has them.
template <class Medium>
void put_all_right(std::span<std::byte> area) {
  if (!put_right(area))
    return;
  const std::uint32_t check = load_le32(area.data() + 8), size = load_le32(area.data() + 12);
  std::size_t at = (64 + std::size_t{size} + 255) / 256 * 256;
  if constexpr (!Medium::is_flash)
    at = Medium::mark;
  for (; at + 32 <= area.size(); at += 256) {
    if (area[at] != std::byte{'v'})
      break;
    store_le32(area.data() + at + 12, check);
    store_le32(area.data() + at + 8, crc32(area.subspan(at + 12, 20)));
  }
}

// What the input has for one area: from its start on, but on blocks the last bytes are its
// mark's, which is too far behind for an input.
template <class Medium>
void put_area(Medium& medium, std::size_t area, std::span<const std::byte> what) {
  if constexpr (!Medium::is_flash) {
    constexpr std::size_t mark_bytes = 72; // a neighbour's head and value fit there too
    if (what.size() >= 2 * mark_bytes) {
      medium.put(area + Medium::mark, what.last(mark_bytes));
      what = what.first(what.size() - mark_bytes);
    }
    what = what.first(std::min(what.size(), Medium::mark));
  }
  medium.put(area, what);
}

template <class Medium>
void one_input(Medium& medium, std::uint8_t how, std::span<const std::byte> input) {
  constexpr std::size_t area = Medium::area;
  // Half of the input for each copy: the start of each area is what there is to find.
  const std::size_t half = std::min(input.size() / 2, area);
  put_area(medium, 0, input.first(half));
  put_area(medium, area, input.subspan(half, std::min(input.size() - half, area)));
  if (how & 2)
    for (const std::size_t at : {Medium::first, Medium::first + area})
      put_all_right<Medium>(std::span(medium.bytes).subspan(at, area));

  auto kept = medium.template place<value_type>("fuzz", how & 4 ? 2 : 1);
  const auto before = medium.all();
  const auto found = medium.run(kept.load());
  require(medium.all() == before);
  if (found.value) {
    bool there = false;
    for (const std::size_t at : {Medium::first + 64, Medium::first + area + 64})
      there |= std::memcmp(before.data() + at, found.value->data(), sizeof(value_type)) == 0;
    require(there);
  }
  if (how & 8)
    (void)medium.run(kept.template load_as<std::uint32_t>(1));
  const value_type wanted{1, how, 3};
  const auto saved = medium.run(kept.save(wanted));
  require(found.kind == thrown::none || saved.kind == found.kind || (how & 8) != 0);
  if (saved.kind == thrown::none) {
    const auto now = medium.run(kept.load());
    require(now.value && *now.value == wanted);
  } else {
    require(medium.all() == before);
  }
  require(medium.run(kept.claim()).kind == thrown::none);
  const auto empty = medium.run(kept.load());
  require(empty.kind == thrown::none && !empty.value);
  require(medium.run(kept.save(wanted)).kind == thrown::none);
  const auto last = medium.run(kept.load());
  require(last.value && *last.value == wanted);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const auto input = std::as_bytes(std::span(data, size)).subspan(1);
  if (data[0] & 1) {
    chip c;
    one_input(c, data[0], input);
  } else {
    disk d;
    one_input(d, data[0], input);
  }
  return 0;
}
