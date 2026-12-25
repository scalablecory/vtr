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

// The checksum of the copy at `at`, and of the marks where a copy of its size has them.
void put_right(std::span<std::byte> area) {
  const std::uint32_t size = load_le32(area.data() + 12);
  if (size > area.size() - 64)
    return;
  const std::uint32_t check = crc32(area.subspan(12, 52 + size));
  store_le32(area.data() + 8, check);
  for (std::size_t at = (64 + size + 255) / 256 * 256; at + 32 <= area.size(); at += 256) {
    if (area[at] != std::byte{'v'})
      break;
    store_le32(area.data() + at + 12, check);
    store_le32(area.data() + at + 8, crc32(area.subspan(at + 12, 20)));
  }
}

template <class Medium>
void one_input(Medium& medium, std::uint8_t how, std::span<const std::byte> input) {
  constexpr std::size_t area = Medium::area;
  // Half of the input for each copy: the start of each area is what there is to find.
  const std::size_t half = std::min(input.size() / 2, area);
  medium.put(0, input.first(half));
  medium.put(area, input.subspan(half, std::min(input.size() - half, area)));
  if (how & 2)
    for (const std::size_t at : {Medium::first, Medium::first + area})
      put_right(std::span(medium.bytes).subspan(at, area));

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
