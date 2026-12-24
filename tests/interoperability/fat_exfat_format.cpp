// A device that one of the two file system libraries, fat and exfat, formats over the volume of
// the other or of itself: at no time does more than one of them find a volume, and what it
// finds is the old one whole or the new one empty, never a part of one under the other's name.
// A backup boot sector is what can break this: exFAT has one in sector 12, where a FAT volume
// has other things. Checked after a whole format, and after a power cut at each of its writes,
// each before a repair and after it.
#include <vtr/block/legacy.hpp>
#include <vtr/block/testing/torn_writes.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace vtr;
using block::tear_shape;

namespace {

// Of each write that is cut.
#if defined(__SANITIZE_ADDRESS__)
constexpr unsigned draws = 10;
#elif defined(__has_feature)
constexpr unsigned draws = __has_feature(address_sanitizer) ? 10 : 40;
#else
constexpr unsigned draws = 40;
#endif

using image = std::vector<std::byte>;
using device = block::legacy::memory_device<8, 64>;

struct disk {
  explicit disk(const image& from)
      : media(from), cache(from), log(512 * 512),
        dev({.block_size = 512, .volatile_cache = true}, media, cache, log) {}
  image media, cache, log;
  device dev;
};

template <class T>
task<void> store(task<T> work, std::optional<T>& out) {
  out.emplace(co_await std::move(work));
}

// Runs `work` to its end over the device's completions, a bounded number of them.
template <class T>
T wait(device& dev, task<T> work) {
  std::optional<T> out;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(store(std::move(work), out), &hook);
  for (long polls = 0; !hook.done && polls < 5'000'000 && dev.poll(); ++polls) {
  }
  REQUIRE(hook.done);
  return std::move(*out);
}

// What the cases call by the same names in the two libraries.
struct fat_library {
  using volume = fat::volume<device, 16>;
  using mount_options = fat::mount_options;
  static constexpr const char* name = "FAT";
  static constexpr std::uint32_t seed = 1; // of its files' contents
  static auto mount(volume& vol, disk& d, std::span<std::byte> cache, mount_options how) {
    return wait(d.dev, vol.mount(d.dev, cache, how));
  }
  static auto check(volume& vol, disk& d) {
    std::vector<std::uint64_t> bits(fat::check_bitmap_words(vol.geometry()));
    return wait(d.dev, fat::check(vol, std::span(bits)));
  }
  static bool repair(volume& vol, disk& d) {
    std::vector<std::uint64_t> bits(fat::repair_bitmap_words(vol.geometry()));
    return wait(d.dev, fat::repair(vol, std::span(bits))).has_value();
  }
};

struct exfat_library {
  using volume = exfat::volume<device, 16>;
  using mount_options = exfat::mount_options;
  static constexpr const char* name = "exFAT";
  static constexpr std::uint32_t seed = 2;
  static auto mount(volume& vol, disk& d, std::span<std::byte> cache, mount_options how) {
    static std::array<std::uint32_t, exfat::upcase_room> upcase; // of one volume at a time
    return wait(d.dev, vol.mount(d.dev, cache, upcase, how));
  }
  static auto check(volume& vol, disk& d) {
    std::vector<std::uint64_t> bits(exfat::check_bitmap_words(vol.geometry()));
    auto found = wait(d.dev, exfat::check(vol, std::span(bits)));
    if (found)
      found->bad_boot_regions = 0; // the other region is good, and the volume whole
    return found;
  }
  static bool repair(volume& vol, disk& d) {
    std::vector<std::uint64_t> bits(exfat::repair_bitmap_words(vol.geometry()));
    return wait(d.dev, exfat::repair(vol, std::span(bits))).has_value();
  }
};

// The devices: the smallest that exFAT takes and one with FAT32's reserved sectors. FAT formats
// the first with its usual options and with ones that put a file's bytes into sector 12.
struct shape_of {
  const char* name;
  std::size_t blocks;
  fat::format_options fat;
};
const std::array devices{
    shape_of{"FAT12", 2048, {}},
    shape_of{"FAT12, short tables", 2048, {.num_fats = 1, .root_entries = 16}},
    shape_of{"FAT32",
             68000,
             {.type = fat::format_options::type_choice::fat32, .sectors_per_cluster = 1}},
};

bool format(fat_library, disk& d, const shape_of& how) {
  std::vector<std::byte> scratch(64 * 512);
  return wait(d.dev, fat::format(d.dev, std::span(scratch), how.fat)).has_value();
}
bool format(exfat_library, disk& d, const shape_of&) {
  std::vector<std::byte> scratch(64 * 512);
  return wait(d.dev, exfat::format(d.dev, std::span(scratch), {.sectors_per_cluster = 1}))
      .has_value();
}

constexpr int files = 6;
std::string path(int i) { return "/F" + std::to_string(i); }
// Each file begins like an exFAT boot sector, as a copy of a card in a file does: the third
// is in sector 12 of the FAT volume with short tables.
image contents(std::uint32_t seed, int i) {
  image bytes(700);
  std::uint32_t x = seed * 100 + static_cast<std::uint32_t>(i) + 1;
  for (std::byte& b : bytes)
    b = static_cast<std::byte>((x = x * 1664525u + 1013904223u) >> 24);
  std::memcpy(bytes.data() + 3, "EXFAT   ", 8);
  bytes[510] = std::byte{0x55};
  bytes[511] = std::byte{0xaa};
  return bytes;
}

// A volume of library `L` with `files` files.
template <class L>
image used(const shape_of& how) {
  disk d(image(how.blocks * 512));
  REQUIRE(format(L{}, d, how));
  typename L::volume vol;
  std::vector<std::byte> cache(16 * 512);
  REQUIRE(L::mount(vol, d, cache, {}));
  for (int i = 0; i < files; ++i) {
    auto file = wait(d.dev, vol.open(path(i), {.create = true}));
    REQUIRE(file);
    image bytes = contents(L::seed, i);
    lease held = lease::borrow(bytes);
    held.commit(static_cast<std::uint32_t>(bytes.size()));
    REQUIRE(wait(d.dev, vol.write(*file, 0, std::move(held))).first);
  }
  REQUIRE(wait(d.dev, vol.unmount()));
  return d.media;
}

enum class found { nothing, empty, old, damaged };

// The names in the root and their bytes: none, all of the old volume's, or something else.
template <class L>
found look(typename L::volume& vol, disk& d) {
  const auto report = L::check(vol, d);
  if (!report || !report->clean())
    return found::damaged;
  if (report->files == 0)
    return found::empty;
  if (report->files != files)
    return found::damaged;
  for (int i = 0; i < files; ++i) {
    auto file = wait(d.dev, vol.open(path(i), {.write = false}));
    if (!file)
      return found::damaged;
    image bytes(1024);
    const auto read = wait(d.dev, vol.read(*file, 0, lease::borrow(bytes)));
    if (!read.first)
      return found::damaged;
    bytes.resize(*read.first);
    if (bytes != contents(L::seed, i))
      return found::damaged;
  }
  return found::old;
}

// What library `L` finds on the device: as it is, and again after a repair that writes.
template <class L>
found in(disk& d) {
  found first = found::nothing;
  for (const bool read_only : {true, false}) {
    typename L::volume vol;
    std::vector<std::byte> cache(16 * 512);
    if (!L::mount(vol, d, cache, {.read_only = read_only})) {
      CHECK(read_only || first == found::nothing);
      return found::nothing;
    }
    if (!read_only && !L::repair(vol, d))
      return found::damaged;
    const found now = look<L>(vol, d);
    if (read_only)
      first = now;
    else if (now != first)
      return found::damaged;
    REQUIRE(wait(d.dev, vol.unmount()));
  }
  return first;
}

struct verdict {
  int none = 0, empty = 0, old = 0; // devices with no volume, an empty one, the old one
  int damaged = 0, both = 0;        // with a part of one; with two volumes
  void add(disk& d) {
    for (int again = 0; again < 2; ++again) { // the second time after both had their repair
      const found one = in<fat_library>(d), other = in<exfat_library>(d);
      damaged += one == found::damaged || other == found::damaged;
      both += one != found::nothing && other != found::nothing;
      const found what = one == found::nothing ? other : one;
      none += what == found::nothing;
      empty += what == found::empty;
      old += what == found::old;
    }
  }
};

// Formats with library `L` over an old volume of either, cut at each write or not at all.
template <class L>
void sweep(bool cut) {
  for (const shape_of& how : devices) {
    if (cut && how.blocks > 2048) // whole formats only: a copy of the device for each cut
      continue;
    const std::array olds{std::pair{"zeros", image(how.blocks * 512)},
                          std::pair{"FAT", used<fat_library>(how)},
                          std::pair{"exFAT", used<exfat_library>(how)}};
    for (const auto& [name, old] : olds)
      for (const tear_shape shape : {tear_shape::any, tear_shape::new_prefix}) {
        verdict seen;
        if (cut) {
          block::testing::cut_each_write<disk>(
              old, shape, draws, [&](disk& d) { (void)format(L{}, d, how); },
              [&](disk& d) { seen.add(d); });
        } else {
          disk d(old);
          REQUIRE(format(L{}, d, how));
          // Other systems' tools may offer to bring a volume back from this one alone.
          const auto backup = std::span(d.media).subspan(std::size_t{12} * 512, 512);
          constexpr bool wants_one = std::is_same_v<L, exfat_library>;
          CHECK_EQ(exfat::parse_boot_sector(backup, 512, how.blocks).has_value(), wants_one);
          seen.add(d);
          CHECK_EQ(seen.empty, 2);
        }
        std::printf("%s (%s) over %s, %s: %d none, %d empty, %d old, %d damaged, %d both\n",
                    L::name, how.name, name,
                    !cut                       ? "whole"
                    : shape == tear_shape::any ? "cut, any"
                                               : "cut, new_prefix",
                    seen.none, seen.empty, seen.old, seen.damaged, seen.both);
        CHECK_EQ(seen.damaged, 0);
        CHECK_EQ(seen.both, 0);
        if (!cut)
          break;
      }
  }
}

} // namespace

TEST_CASE("after fat::format only fat finds a volume, an empty one") { sweep<fat_library>(false); }

TEST_CASE("after exfat::format only exfat finds a volume, an empty one") {
  sweep<exfat_library>(false);
}

TEST_CASE("a fat::format cut short leaves the old volume, none or the new one") {
  sweep<fat_library>(true);
}

TEST_CASE("an exfat::format cut short leaves the old volume, none or the new one") {
  sweep<exfat_library>(true);
}
