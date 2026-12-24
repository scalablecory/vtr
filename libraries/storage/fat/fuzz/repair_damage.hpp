// What fat_repair_fuzz does, apart from the trap: a volume of each FAT type with files whose
// bytes and clusters are known, damage read from the fuzzer's input, a repair, and the question
// whether each file the damage did not touch is still there byte for byte.
//
// Untouched is decided by the images, not by the damage (`vtr/block/testing/kept_files.hpp`):
// each file has the list of bytes it rests on, and is untouched when none of them differs. A
// file rests on its short entry and its long name's; on its clusters' entries in the active
// FAT; on the same of every directory above it, with that directory's "." and ".."; and on
// the root's chain on FAT32. The rest may hold anything: other files' sizes, first clusters
// and chains that run into this one, the other copy of the FAT, loops of directories.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/testing/kept_files.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace vtr::fat::fuzzing {

using block::testing::contents;
using block::testing::file_claim;
using block::testing::found_file;
using block::testing::image_part;
using block::testing::kept_file;
using block::testing::must;

using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9
using sample_volume = fat::volume<device, 8>;
using image_bytes = std::vector<std::byte>;

// A volume mounted from `disk`, which it writes to, and the calls that run an operation on it
// to its end.
struct mounted {
  explicit mounted(image_bytes& disk)
      : dev({.block_size = 512, .volatile_cache = false}, disk, {}, log) {}

  template <class T>
  T wait(task<T> work) {
    std::optional<T> out;
    start_detached(store(std::move(work), out));
    for (long i = 0; i < 10'000'000 && !out && dev.poll(); ++i) {
    }
    must(out.has_value());
    return std::move(*out);
  }
  bool mount(fat::mount_options how = {}) { return wait(vol.mount(dev, cache, how)).has_value(); }

  static fat::file handle(const entry_info& entry) {
    fat::file f;
    f.first_cluster = entry.first_cluster;
    f.size = entry.size;
    f.attributes = entry.attributes;
    f.entry = entry.where();
    f.writable = false;
    return f;
  }
  // Up to `size` bytes of `entry`'s file, in pieces; fewer after an error.
  image_bytes read(const entry_info& entry, std::size_t size) {
    image_bytes all, piece(2048);
    fat::file f = handle(entry);
    while (all.size() < size) {
      auto [n, back] = wait(vol.read(f, all.size(), lease::borrow(piece)));
      if (!n || *n == 0)
        break;
      all.insert(all.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(*n));
    }
    return all;
  }
  // Every entry of `dir`; the listing ends at an error too.
  std::vector<entry_info> list(const fat::file& dir) {
    std::vector<entry_info> all;
    dir_cursor at = vol.list(dir);
    while (auto entry = wait(vol.next(at)))
      all.push_back(*entry);
    return all;
  }

  template <class T>
  static task<void> store(task<T> work, std::optional<T>& out) {
    out.emplace(co_await std::move(work));
  }

  image_bytes log = image_bytes(16 * 512), cache = image_bytes(8 * 512);
  device dev;
  sample_volume vol;
};

inline std::size_t place(const slot_pos& p) noexcept {
  return static_cast<std::size_t>(p.lba) * 512 + p.offset;
}

// The sound volume, and what the damage may choose from. `image` is the disk's first part:
// what follows it is zero, before and after a repair, since nothing there is in use.
struct sample {
  image_bytes image;
  std::size_t disk_bytes = 0;
  fat::layout geo;
  std::vector<kept_file> files;
  std::vector<std::size_t> entries;     // every short entry
  std::vector<std::size_t> dir_sectors; // every sector of a directory that has entries
  std::size_t fat = 0;                  // where the active FAT starts

  file_claim claim_at(std::span<const std::byte> in, std::size_t at) const noexcept {
    const std::uint64_t high = geo.type == fat_type::fat32 ? load_le16(&in[at + 20]) : 0;
    const std::uint32_t size = load_le32(&in[at + 28]);
    return {high << 16 | load_le16(&in[at + 26]), size, size, false};
  }
  // Cluster `c`'s entry in the FAT that starts at `table`: the bits that are its own.
  std::vector<image_part> link_parts(std::uint32_t c) const {
    if (geo.type == fat_type::fat32)
      return {{fat + c * 4uz, 3}, {fat + c * 4uz + 3, 1, std::byte{0x0f}}};
    if (geo.type == fat_type::fat16)
      return {{fat + c * 2uz, 2}};
    const std::size_t at = fat + c * 3uz / 2;
    if (c % 2 != 0)
      return {{at, 1, std::byte{0xf0}}, {at + 1, 1}};
    return {{at, 1}, {at + 1, 1, std::byte{0x0f}}};
  }
  std::uint32_t next(std::uint32_t c) const {
    if (geo.type == fat_type::fat32)
      return load_le32(&image[fat + c * 4uz]) & 0x0fffffff;
    if (geo.type == fat_type::fat16)
      return load_le16(&image[fat + c * 2uz]);
    const std::uint32_t both = load_le16(&image[fat + c * 3uz / 2]);
    return c % 2 != 0 ? both >> 4 : both & 0xfff;
  }
  void link(image_bytes& in, std::size_t table, std::uint32_t c, std::uint32_t to) const {
    if (geo.type == fat_type::fat32) {
      store_le32(&in[table + c * 4uz], to);
    } else if (geo.type == fat_type::fat16) {
      store_le16(&in[table + c * 2uz], static_cast<std::uint16_t>(to));
    } else {
      std::byte* at = &in[table + c * 3uz / 2];
      const std::uint32_t was = load_le16(at);
      const std::uint32_t both = c % 2 != 0 ? (was & 0xf) | to << 4 : (was & 0xf000) | (to & 0xfff);
      store_le16(at, static_cast<std::uint16_t>(both));
    }
  }
};

inline void append(mounted& on, std::string_view path, image_bytes data) {
  auto f = on.wait(on.vol.open(path, {.create = true}));
  must(f.has_value());
  lease held = lease::borrow(data);
  held.commit(static_cast<std::uint32_t>(data.size()));
  must(on.wait(on.vol.write(*f, f->size, std::move(held))).first.has_value());
}

// Builds sample::files by walking the sound volume.
class surveyor {
public:
  surveyor(sample& into, mounted& from) : out_(into), on_(from) {}

  void run() {
    std::vector<image_part> parts;
    if (out_.geo.type == fat_type::fat32)
      add_chain(parts, out_.geo.root_cluster);
    walk(on_.vol.root(), "", parts, {});
  }

private:
  std::vector<std::uint32_t> chain(std::uint32_t head) const {
    std::vector<std::uint32_t> out;
    for (std::uint32_t c = head; out_.geo.valid_cluster(c); c = out_.next(c))
      out.push_back(c);
    return out;
  }
  void add_chain(std::vector<image_part>& to, std::uint32_t head) const {
    for (const std::uint32_t c : chain(head))
      for (const image_part& part : out_.link_parts(c))
        to.push_back(part);
  }

  // `parts` and `before`: what the directory itself rests on.
  void walk(const fat::file& dir, const std::string& path, const std::vector<image_part>& parts,
            const std::vector<std::size_t>& before) {
    std::vector<std::size_t> slots;
    const auto add_sectors = [&](std::uint64_t lba, std::uint32_t count) {
      for (std::uint32_t k = 0; k < count; ++k) {
        const auto at = static_cast<std::size_t>(lba + k) * 512;
        if (out_.image[at] != std::byte{0})
          out_.dir_sectors.push_back(at);
        for (std::size_t i = 0; i < 512; i += 32)
          slots.push_back(at + i);
      }
    };
    if (dir.root && out_.geo.type != fat_type::fat32)
      add_sectors(out_.geo.root_start, out_.geo.root_sectors);
    else
      for (const std::uint32_t c : chain(dir.first_cluster))
        add_sectors(out_.geo.cluster_sector(c), out_.geo.sectors_per_cluster);
    for (const entry_info& entry : on_.list(dir)) {
      const std::size_t at = place(entry.where());
      out_.entries.push_back(at);
      kept_file file{.path = path + "/" + std::string(entry.name_view()),
                     .entry = at,
                     .claim = out_.claim_at(out_.image, at),
                     .bytes = on_.read(entry, entry.size),
                     .rests_on = parts,
                     .before = before};
      for (std::size_t i = 0; i < entry.slot_count; ++i)
        file.rests_on.push_back({place(entry.slots[i]), 32});
      add_chain(file.rests_on, entry.first_cluster);
      file.before.insert(file.before.end(), slots.begin(),
                         std::ranges::find(slots, place(entry.slots[0])));
      if (!entry.is_dir()) {
        out_.files.push_back(std::move(file));
        continue;
      }
      const auto head = static_cast<std::size_t>(out_.geo.cluster_sector(entry.first_cluster));
      file.rests_on.push_back({head * 512, 64}); // "." and ".."
      walk(mounted::handle(entry), file.path, file.rests_on, file.before);
    }
  }

  sample& out_;
  mounted& on_;
};

inline sample make_sample(fat_type type) {
  using choice = fat::format_options::type_choice;
  const std::size_t blocks = type == fat_type::fat12 ? 256 : type == fat_type::fat16 ? 4400 : 66600;
  image_bytes disk(blocks * 512);
  const auto on = std::make_unique<mounted>(disk);
  image_bytes scratch(64 * 512);
  must(on->wait(fat::format(on->dev, std::span(scratch),
                            {.type = type == fat_type::fat12   ? choice::fat12
                                     : type == fat_type::fat16 ? choice::fat16
                                                               : choice::fat32,
                             .sectors_per_cluster = 1,
                             .root_entries = 64}))
           .has_value());
  must(on->mount());
  const auto dir = [&](std::string_view path) { must(on->wait(on->vol.mkdir(path)).has_value()); };
  append(*on, "/FIRST", contents(1, 100));
  append(*on, "/A longer name than one entry holds", contents(2, 2500));
  dir("/dir");
  for (std::uint32_t i = 0; i < 4; ++i) { // two chains, each through the other
    append(*on, "/even", contents(10 + i, 512));
    append(*on, "/dir/odd", contents(20 + i, 512));
  }
  dir("/dir/deeper");
  append(*on, "/dir/deeper/last", contents(3, 1300));
  dir("/many");
  for (char c = 'a'; c < 'a' + 12; ++c) // more entries than the directory's first cluster has
    append(*on, std::string("/many/") + c, contents(static_cast<std::uint32_t>(c), 40));
  append(*on, "/none", {});
  must(on->wait(on->vol.sync()).has_value());
  // A file that looks like a directory with entries in it.
  const auto many = on->wait(on->vol.stat("/many"));
  must(many.has_value());
  const auto at =
      static_cast<std::ptrdiff_t>(on->vol.geometry().cluster_sector(many->first_cluster) * 512);
  append(*on, "/image", image_bytes(disk.begin() + at, disk.begin() + at + 512));
  must(on->wait(on->vol.unmount()).has_value());

  const auto again = std::make_unique<mounted>(disk);
  must(again->mount({.read_only = true}));
  sample s;
  s.geo = again->vol.geometry();
  s.disk_bytes = disk.size();
  const auto used = std::ranges::find_last_if(disk, [](std::byte b) { return b != std::byte{0}; });
  const std::size_t end = static_cast<std::size_t>(used.begin() - disk.begin());
  s.image.assign(disk.begin(), disk.begin() + static_cast<std::ptrdiff_t>((end / 512 + 1) * 512));
  s.fat = (s.geo.reserved + std::size_t{s.geo.active_fat} * s.geo.fat_sectors) * 512;
  surveyor(s, *again).run();
  return s;
}

// Writes `value` into one field of the short entry at `at`.
inline void set_field(image_bytes& image, std::size_t at, std::uint8_t what, std::uint16_t value) {
  switch (what % 5) {
  case 0: // the first cluster
    store_le16(&image[at + 26], value);
    break;
  case 1: // the size
    store_le32(&image[at + 28], value);
    break;
  case 2: // a size past the volume
    store_le32(&image[at + 28], std::uint32_t{value} << 16 | 1);
    break;
  case 3: // the attributes: a file, a directory, a part of a long name
    image[at + 11] = static_cast<std::byte>(value & 0xff);
    break;
  case 4: // the first cluster's upper half
    store_le16(&image[at + 20], value);
    break;
  }
}

// Damages `image` as `input` says, five bytes a step, at most 16 steps:
//   a field of a short entry; the first cluster and size of one entry written into another; a
//   FAT entry, in the active copy, the other or both; or any byte of a directory.
inline void damage(const sample& s, std::span<const std::uint8_t> input, image_bytes& image) {
  for (int step = 0; step < 16 && input.size() >= 5; ++step, input = input.subspan(5)) {
    const std::uint8_t which = input[1], what = input[2];
    const auto value = static_cast<std::uint16_t>(input[3] | input[4] << 8);
    const std::size_t entry = s.entries[which % s.entries.size()];
    switch (input[0] % 4) {
    case 0:
      set_field(image, entry, what, value);
      break;
    case 1: {
      const std::size_t from = s.entries[what % s.entries.size()];
      std::memmove(&image[entry + 20], &image[from + 20], 2);
      std::memmove(&image[entry + 26], &image[from + 26], 6);
      break;
    }
    case 2: { // the first 256 clusters hold all that is in use
      const std::uint32_t cluster = 2 + which % std::min(s.geo.cluster_count, 254u);
      const std::uint32_t to = value >= 0xfff0 ? (s.geo.eoc() & ~15u) | (value & 15) : value;
      const std::size_t first = std::size_t{s.geo.reserved} * 512;
      if (what % 4 != 1)
        s.link(image, s.fat, cluster, to);
      if (what % 4 != 0)
        s.link(image, first + std::size_t{s.geo.num_fats - 1u} * s.geo.fat_sectors * 512, cluster,
               to);
      break;
    }
    case 3: {
      const std::size_t sector = s.dir_sectors[which % s.dir_sectors.size()];
      image[sector + (what | (input[3] & 1u) << 8)] = static_cast<std::byte>(input[4]);
      break;
    }
    }
  }
}

// Every file the volume lists; a directory is listed once.
inline std::vector<found_file> list_files(mounted& on, const sample& sound,
                                          std::span<const std::byte> damaged) {
  std::vector<found_file> out;
  std::vector<fat::file> todo{on.vol.root()};
  std::vector<std::uint32_t> seen;
  while (!todo.empty() && seen.size() < 200) {
    const fat::file dir = todo.back();
    todo.pop_back();
    if (std::ranges::find(seen, dir.first_cluster) != seen.end())
      continue;
    seen.push_back(dir.first_cluster);
    for (const entry_info& entry : on.list(dir)) {
      if (entry.is_dir()) {
        todo.push_back(mounted::handle(entry));
        continue;
      }
      const std::size_t at = place(entry.where());
      out.push_back({at, at + 32 <= damaged.size() ? sound.claim_at(damaged, at) : file_claim{},
                     on.read(entry, std::min<std::size_t>(entry.size, 4096))});
    }
  }
  return out;
}

// Repairs the volume that starts with `image` (damaged; it gets what the repair wrote) on
// `disk`, zeros past the image, and returns the first file that the damage left alone and that
// is gone or changed; nullptr when there is none, or when the volume does not mount. A repair
// that gives up is held to the same, and one that succeeds to a volume that checks clean (but
// for a wrong "." or "..", which it leaves). With `how`, the repair with options.
inline const kept_file* lost_by_repair(const sample& s, image_bytes& image, image_bytes& disk,
                                       const fat::repair_options* how = nullptr) {
  const image_bytes damaged = image;
  std::ranges::copy(image, disk.begin());
  {
    const auto on = std::make_unique<mounted>(disk);
    if (!on->mount())
      return nullptr;
    std::vector<std::uint64_t> words(fat::repair_bitmap_words(on->vol.geometry()));
    const auto done = how == nullptr ? on->wait(fat::repair(on->vol, std::span(words)))
                                     : on->wait(fat::repair(on->vol, std::span(words), *how));
    if (done) {
      auto left = on->wait(fat::check(on->vol, std::span(words)));
      must(left.has_value());
      left->bad_dot_entries = 0;
      must(left->clean());
    }
  } // what the device holds counts: the volume is not unmounted
  std::copy_n(disk.begin(), image.size(), image.begin());
  const auto again = std::make_unique<mounted>(disk);
  if (!again->mount())
    return s.files.data(); // it mounted before
  return block::testing::lost_file(s.files, s.image, damaged, list_files(*again, s, damaged));
}

} // namespace vtr::fat::fuzzing
