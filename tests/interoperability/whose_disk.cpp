// Whose disk is it? Each of the project's writers of a whole disk (a partition table of either
// kind, a FAT volume with one or two tables, an exFAT volume) over what each other one left,
// and then every reader asked. After a whole write the writer's reader finds its own and no
// other finds anything. After a power cut at any of its writes at most one reader finds
// something, and that is the old disk's or the new one's.
//
// What a volume holds is not looked at here (fat_exfat_format.cpp does that): a reader's
// answer is that it mounts, or that read_table() gives a table.
#include <vtr/block/legacy.hpp>
#include <vtr/block/testing/torn_writes.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace vtr;
namespace pt = vtr::partition;
using block::tear_shape;

namespace {

constexpr std::size_t blocks = 2048, sector = 512; // the smallest that exFAT takes
constexpr unsigned draws = 6;                      // of each write that is cut

using image = std::vector<std::byte>;
using device = block::legacy::memory_device<4, 16>;

struct disk {
  explicit disk(const image& from)
      : media(from), cache(from), log(128 * sector), dev({}, media, cache, log) {}
  image media, cache, log;
  device dev;
};

template <class T>
task<void> store(task<T> work, std::optional<T>& out) {
  out.emplace(co_await std::move(work));
}

template <class T>
T wait(device& dev, task<T> work) {
  std::optional<T> out;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(store(std::move(work), out), &hook);
  for (int polls = 0; !hook.done && polls < 1'000'000 && dev.poll(); ++polls) {
  }
  REQUIRE(hook.done);
  return std::move(*out);
}

enum class kind : std::uint8_t { blank, mbr, gpt, fat_one, fat_two, exfat };
constexpr std::array every_kind{kind::blank,   kind::mbr,     kind::gpt,
                                kind::fat_one, kind::fat_two, kind::exfat};
constexpr const char* name_of(kind k) {
  constexpr const char* names[] = {"blank",           "MBR",  "GPT", "FAT, one copy",
                                   "FAT, two copies", "exFAT"};
  return names[static_cast<int>(k)];
}

// Writes `count` blocks of `from` where they belong and makes them durable.
task<bool> put(device& dev, std::span<std::byte> from, std::uint64_t first, std::size_t count) {
  lease data = lease::borrow(from.subspan(static_cast<std::size_t>(first) * sector));
  data.commit(static_cast<std::uint32_t>(count * sector));
  if (!(co_await dev.write_blocks(first, std::move(data))).status)
    co_return false;
  co_return (co_await dev.flush()).has_value();
}

// A table is built in memory by the library; it goes to the disk in the order that build.hpp
// gives.
task<bool> write_table(device& dev, kind what) {
  image whole(blocks * sector);
  auto first = co_await dev.read_blocks(0, 1, lease::borrow(std::span(whole).first(sector)));
  if (!first.status)
    co_return false;
  image zeros(sector);
  if (!co_await put(dev, zeros, 0, 1))
    co_return false;
  if (what == kind::mbr) {
    const pt::mbr_entry one[] = {{.type = 0x0c, .first = 64, .count = blocks - 64}};
    if (!pt::build_mbr(std::span(whole).first(sector), one, 0x12345678, blocks))
      co_return false;
    co_return co_await put(dev, whole, 0, 1);
  }
  const auto usable = pt::layout_for(blocks, sector);
  const pt::gpt_spec one[] = {{pt::type_guid::basic_data, pt::type_guid::linux_data,
                               usable.first_usable, usable.last_usable, 0, "all"}};
  if (!pt::build_gpt(whole, sector, pt::type_guid::efi_system, one))
    co_return false;
  if (!co_await put(dev, whole, blocks - 33, 33))
    co_return false;
  if (!co_await put(dev, whole, 1, 33))
    co_return false;
  co_return co_await put(dev, whole, 0, 1);
}

bool write(disk& d, kind what) {
  std::vector<std::byte> scratch(64 * sector);
  switch (what) {
  case kind::blank:
    return true;
  case kind::mbr:
  case kind::gpt:
    return wait(d.dev, write_table(d.dev, what));
  case kind::fat_one:
    return wait(d.dev, fat::format(d.dev, std::span(scratch), {.num_fats = 1, .root_entries = 16}))
        .has_value();
  case kind::fat_two:
    return wait(d.dev, fat::format(d.dev, std::span(scratch))).has_value();
  case kind::exfat:
    return wait(d.dev, exfat::format(d.dev, std::span(scratch), {.sectors_per_cluster = 1}))
        .has_value();
  }
  return false;
}

// Who finds something on the disk: a bit for each reader.
enum : unsigned { nobody = 0, by_table = 1, by_fat = 2, by_exfat = 4 };
unsigned reader_of(kind k) {
  return k == kind::blank                   ? nobody
         : k == kind::mbr || k == kind::gpt ? by_table
         : k == kind::exfat                 ? by_exfat
                                            : by_fat;
}
unsigned who_finds(disk& d) {
  unsigned finders = nobody;
  alignas(64) std::byte block[sector];
  lease buffer = lease::borrow(block);
  const auto table = wait(d.dev, pt::read_table<4>(d.dev, buffer));
  if (table && table->k != pt::kind::none)
    finders |= by_table;
  std::vector<std::byte> cache(8 * sector);
  fat::volume<device, 8> as_fat;
  if (wait(d.dev, as_fat.mount(d.dev, cache, {.read_only = true})))
    finders |= by_fat;
  static std::array<std::uint32_t, exfat::upcase_room> letters;
  exfat::volume<device, 8> as_exfat;
  if (wait(d.dev, as_exfat.mount(d.dev, cache, letters, {.read_only = true})))
    finders |= by_exfat;
  return finders;
}
std::string names_of(unsigned finders) {
  std::string all;
  for (const auto& [bit, name] :
       {std::pair{by_table, "table "}, std::pair{by_fat, "FAT "}, std::pair{by_exfat, "exFAT "}})
    if ((finders & bit) != 0)
      all += name;
  return all.empty() ? "nobody " : all;
}

image made(kind k) {
  disk d(image(blocks * sector));
  REQUIRE(write(d, k));
  return d.media;
}

} // namespace

TEST_CASE(
    "whose disk: after a whole write over any other disk only the writer's reader finds one") {
  for (const kind before : every_kind) {
    const image old = made(before);
    for (const kind writer : every_kind) {
      if (writer == kind::blank)
        continue;
      disk d(old);
      REQUIRE(write(d, writer));
      CHECK_EQ(name_of(writer) + std::string(" over ") + name_of(before) + ": " +
                   names_of(who_finds(d)),
               name_of(writer) + std::string(" over ") + name_of(before) + ": " +
                   names_of(reader_of(writer)));
    }
  }
}

TEST_CASE("whose disk: a write cut short leaves the old disk, the new one, or nobody's") {
  for (const kind before : every_kind) {
    const image old = made(before);
    for (const kind writer : every_kind) {
      if (writer == kind::blank)
        continue;
      int cuts = 0, several = 0, foreign = 0;
      for (const tear_shape shape : {tear_shape::any, tear_shape::new_prefix})
        cuts += block::testing::cut_each_write<disk>(
            old, shape, draws, [&](disk& d) { (void)write(d, writer); },
            [&](disk& d) {
              const unsigned found = who_finds(d);
              several += (found & (found - 1)) != 0;
              foreign += (found & ~(reader_of(before) | reader_of(writer))) != 0;
            });
      std::printf("%-15s over %-15s: %3d cuts, %d with two finders, %d with a third's\n",
                  name_of(writer), name_of(before), cuts, several, foreign);
      CHECK(cuts > 0);
      CHECK_EQ(several, 0);
      CHECK_EQ(foreign, 0);
    }
  }
}
