// A damaged disk in an any_drive, which has to choose the file system by it. The input is what to
// do to a sound disk: its first byte chooses the disk, and each four bytes after it are one damage
// to where the choice is made: the table, or the first blocks of a volume. Then each call ends,
// with a value or with a vtr failure, and:
//  - what only reads writes nothing;
//  - what append() returned for is there for the next call, so both chose the same volume;
//  - an erase_and_format() that threw has written nothing, and after one the drive keeps files.
// What the drive of each file system does with a damaged volume is for the targets of `drive`.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/partition/build.hpp>

namespace {

using namespace vtr;
using device = block::memory_device<>;
using image = std::vector<std::byte>;
constexpr std::size_t block_size = 512, volume_blocks = 2048;
constexpr const char* path = "/OURS.TXT";

void check(bool holds) {
  if (!holds)
    __builtin_trap();
}

template <class T>
task<void> try_it(task<T> call, std::optional<T>& out) {
  try {
    out.emplace(co_await std::move(call));
  } catch (const failure&) {
  }
}
task<void> try_it(task<void> call, bool& out) {
  try {
    co_await std::move(call);
    out = true;
  } catch (const failure&) {
  }
}
// What the call returned, or nothing after a vtr failure.
template <class T>
std::optional<T> returned(device& disk, task<T> call) {
  std::optional<T> out;
  exec::run(try_it(std::move(call), out), disk);
  return out;
}
bool returned(device& disk, task<void> call) {
  bool out = false;
  exec::run(try_it(std::move(call), out), disk);
  return out;
}

template <template <class...> class Drive>
image volume(bool has_file) {
  image bytes(volume_blocks * block_size);
  device disk({.block_size = block_size, .volatile_cache = false}, bytes, {}, {});
  Drive drive(disk);
  check(returned(disk, drive.erase_and_format()));
  check(returned(disk, drive.append(has_file ? path : "/other", "old\n")));
  return bytes;
}
template <class... T>
using fat_drive = fat::drive<T...>;
template <class... T>
using exfat_drive = exfat::drive<T...>;

// Both volumes, each in a partition.
image divided(const image& fat, const image& exfat) {
  image bytes((1 + 2 * volume_blocks) * block_size);
  std::ranges::copy(fat, bytes.begin() + block_size);
  std::ranges::copy(exfat, bytes.begin() + (1 + volume_blocks) * block_size);
  const std::array<partition::mbr_entry, 2> entries = {
      {{.type = 0x06, .first = 1, .count = volume_blocks},
       {.type = 0x07, .first = 1 + volume_blocks, .count = volume_blocks}}};
  if (!partition::build_mbr(std::span(bytes).first(block_size), entries, 0x6a7e))
    __builtin_trap();
  return bytes;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  static const std::array<image, 6> sound = [] {
    const image fat = volume<fat_drive>(true), fat_other = volume<fat_drive>(false);
    const image exfat = volume<exfat_drive>(true), exfat_other = volume<exfat_drive>(false);
    return std::array{fat,
                      exfat,
                      divided(fat, exfat_other),
                      divided(fat_other, exfat),
                      divided(fat_other, exfat_other),
                      image(volume_blocks * block_size)};
  }();
  image media = sound[data[0] % sound.size()];
  std::span<const std::uint8_t> steps(data + 1, size - 1);
  for (int step = 0; step < 16 && steps.size() >= 4; ++step, steps = steps.subspan(4)) {
    constexpr std::size_t starts[3] = {0, 1, 1 + volume_blocks};
    const std::size_t where = steps[1] | std::size_t{steps[2]} << 8;
    media[(starts[steps[0] % 3] * block_size + where % (4 * block_size)) % media.size()] =
        static_cast<std::byte>(steps[3]);
  }

  const image before = media;
  device disk({.block_size = block_size, .volatile_cache = false}, media, {}, {});
  any_drive<device> drive(disk, {.ours = path});
  std::vector<char> memory(100);
  const std::span<char> into(memory);
  (void)returned(disk, drive.holds(path));
  (void)returned(disk, drive.list("/", {.at_most = 50}));
  (void)returned(disk, drive.read(path, 3, into));
  (void)returned(disk, drive.free_bytes());
  check(media == before);

  if (returned(disk, drive.append(path, "a line\n"))) {
    check(returned(disk, drive.holds(path)) == true);
    const auto all = returned(disk, drive.load(path, into));
    check(!all || (*all && (*all)->ends_with("a line\n")));
  }
  (void)returned(disk, drive.repair());
  const image used = media;
  bool erased = returned(disk, drive.erase_and_format());
  if (!erased) {
    check(media == used);
    erased = returned(disk, drive.erase_whole_disk());
  }
  if (erased) {
    check(returned(disk, drive.keep(path, "kept")));
    const auto all = returned(disk, drive.load(path, into));
    check(all && *all && **all == "kept");
  }
  return 0;
}
