// What exfat_repair_fuzz does, apart from the trap: a volume with files whose bytes and
// clusters are known, damage read from the fuzzer's input, a repair, and the question whether
// each file the damage did not touch is still there byte for byte.
//
// Untouched is decided by the images, not by the damage (`vtr/block/testing/kept_files.hpp`):
// each file has the list of bytes it rests on, and is untouched when none of them differs. A
// file rests on its entry set; on the bitmap's bits of its clusters, and on their FAT entries
// when it is a chain; on the same three of every directory above it; and on those of the
// bitmap, the up-case table and the root, without which the volume does not mount. The rest
// may hold anything: other files' lengths and first clusters that run into this one, entry
// sets broken or repeated, loops of directories.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/testing/kept_files.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>

namespace vtr::exfat::fuzzing {

using block::testing::contents;
using block::testing::file_claim;
using block::testing::found_file;
using block::testing::image_part;
using block::testing::kept_file;
using block::testing::must;

inline constexpr std::size_t sample_blocks = 2048; // 1 MiB, the smallest volume
using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9
using sample_volume = exfat::volume<device, 8>;
using image_bytes = std::vector<std::byte>;

// A volume mounted from `image`, which it writes to, and the calls that run an operation on it
// to its end.
struct mounted {
  explicit mounted(image_bytes& image)
      : dev({.block_size = 512, .volatile_cache = false}, image, {}, log) {}

  template <class T>
  T wait(task<T> work) {
    std::optional<T> out;
    start_detached(store(std::move(work), out));
    for (long i = 0; i < 10'000'000 && !out && dev.poll(); ++i) {
    }
    must(out.has_value());
    return std::move(*out);
  }
  bool mount() { return wait(vol.mount(dev, cache, upcase)).has_value(); }

  // Up to `size` bytes of `f`, in pieces; fewer after an error.
  image_bytes read(exfat::file f, std::uint64_t size) {
    image_bytes all, piece(2048);
    while (all.size() < size) {
      auto [n, back] = wait(vol.read(f, all.size(), lease::borrow(piece)));
      if (!n || *n == 0)
        break;
      all.insert(all.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(*n));
    }
    if (all.size() > size)
      all.resize(size);
    return all;
  }
  // Every entry of `dir`; the listing ends at an error too.
  std::vector<exfat::entry_info> list(const exfat::file& dir) {
    std::vector<exfat::entry_info> all;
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
  std::vector<std::uint32_t> upcase = std::vector<std::uint32_t>(exfat::upcase_room);
  device dev;
  sample_volume vol;
};

inline std::size_t place(const slot_pos& p) noexcept {
  return static_cast<std::size_t>(p.lba) * 512 + p.offset;
}

// The claim of the entry set at `at` in `image`.
inline file_claim claim_at(std::span<const std::byte> image, std::size_t at) noexcept {
  const std::byte* stream = image.data() + at + 32; // the sample's sets lie in one piece
  return {load_le32(stream + 20), load_le64(stream + 24), load_le64(stream + 8),
          (std::to_integer<int>(stream[1]) & 2) != 0};
}

// The sound volume, and what the damage may choose from.
struct sample {
  image_bytes image;
  exfat::layout geo;
  std::vector<kept_file> files;
  struct set_place {
    std::size_t at = 0;    // in the image
    std::size_t count = 0; // entries
  };
  std::vector<set_place> sets;          // every entry set's
  std::vector<std::uint32_t> dir_heads; // every directory cluster
  std::size_t bitmap = 0, fat = 0;      // where the two start in the image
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
    const std::byte* root = out_.image.data() + cluster_at(out_.geo.root_cluster);
    std::vector<image_part> parts = chain_parts(out_.geo.root_cluster);
    for (std::size_t i = 0; i < 3; ++i) { // the label, the bitmap and the up-case table
      const std::byte* entry = root + 32 * i;
      const auto type = std::to_integer<std::uint8_t>(entry[0]);
      parts.push_back({cluster_at(out_.geo.root_cluster) + 32 * i, 32});
      if (type != entry_type::bitmap && type != entry_type::upcase)
        continue;
      if (type == entry_type::bitmap)
        out_.bitmap = cluster_at(load_le32(entry + 20));
      system_.push_back(load_le32(entry + 20));
    }
    must(out_.bitmap != 0);
    for (const std::uint32_t head : system_)
      add(parts, chain_parts(head));
    add_bits(parts, out_.geo.root_cluster, 0, false);
    for (const std::uint32_t head : system_)
      add_bits(parts, head, 0, false);
    walk(on_.vol.root(), "", parts, {});
  }

private:
  std::size_t cluster_at(std::uint32_t c) const {
    return static_cast<std::size_t>(out_.geo.cluster_sector(c)) * 512;
  }
  std::uint32_t next(std::uint32_t c) const { return load_le32(&out_.image[out_.fat + c * 4uz]); }
  static void add(std::vector<image_part>& to, const std::vector<image_part>& more) {
    to.insert(to.end(), more.begin(), more.end());
  }
  std::vector<image_part> chain_parts(std::uint32_t head) const {
    std::vector<image_part> out;
    for (std::uint32_t c = head; out_.geo.valid_cluster(c); c = next(c))
      out.push_back({out_.fat + c * 4uz, 4});
    return out;
  }
  // The clusters from `head`: `count` in a row, or its chain.
  std::vector<std::uint32_t> clusters(std::uint32_t head, std::uint64_t count, bool row) const {
    std::vector<std::uint32_t> out;
    if (row)
      for (std::uint32_t i = 0; i < count; ++i)
        out.push_back(head + i);
    else
      for (std::uint32_t c = head; out_.geo.valid_cluster(c); c = next(c))
        out.push_back(c);
    return out;
  }
  void add_bits(std::vector<image_part>& to, std::uint32_t head, std::uint64_t count,
                bool row) const {
    for (const std::uint32_t c : clusters(head, count, row))
      to.push_back({out_.bitmap + (c - 2) / 8, 1, std::byte{1} << ((c - 2) % 8)});
  }

  // `parts` and `before`: what the directory itself rests on.
  void walk(const exfat::file& dir, const std::string& path, const std::vector<image_part>& parts,
            const std::vector<std::size_t>& before) {
    std::vector<std::size_t> slots;
    for (const std::uint32_t c :
         clusters(dir.first_cluster, dir.size / out_.geo.cluster_bytes, dir.contiguous)) {
      out_.dir_heads.push_back(c);
      for (std::size_t i = 0; i < out_.geo.cluster_bytes; i += 32)
        slots.push_back(cluster_at(c) + i);
    }
    for (const entry_info& entry : on_.list(dir)) {
      const std::size_t at = place(entry.slots[0]);
      must(place(entry.slots[entry.slot_count - 1]) == at + (entry.slot_count - 1) * 32uz);
      out_.sets.push_back({at, entry.slot_count});
      kept_file file{.path = path + "/" + std::string(entry.name_view()),
                     .entry = at,
                     .claim = claim_at(out_.image, at),
                     .bytes = on_.read(on_.vol.handle(entry), entry.valid),
                     .rests_on = parts,
                     .before = before};
      file.rests_on.push_back({at, entry.slot_count * 32uz});
      const std::uint64_t count =
          (entry.size + out_.geo.cluster_bytes - 1) / out_.geo.cluster_bytes;
      if (!entry.contiguous)
        add(file.rests_on, chain_parts(entry.first_cluster));
      if (count != 0)
        add_bits(file.rests_on, entry.first_cluster, count, entry.contiguous);
      file.before.insert(file.before.end(), slots.begin(), std::ranges::find(slots, at));
      if (entry.is_dir())
        walk(on_.vol.handle(entry), file.path, file.rests_on, file.before);
      else
        out_.files.push_back(std::move(file));
    }
  }

  sample& out_;
  mounted& on_;
  std::vector<std::uint32_t> system_;
};

inline sample make_sample() {
  image_bytes image(sample_blocks * 512);
  const auto on = std::make_unique<mounted>(image);
  image_bytes scratch(64 * 512);
  must(
      on->wait(exfat::format(on->dev, std::span(scratch), {.sectors_per_cluster = 2})).has_value());
  must(on->mount());
  const auto dir = [&](std::string_view path) { must(on->wait(on->vol.mkdir(path)).has_value()); };
  append(*on, "/first", contents(1, 100));
  append(*on, "/A longer name than one entry holds", contents(2, 5000));
  dir("/dir");
  for (std::uint32_t i = 0; i < 4; ++i) { // two chains, each through the other
    append(*on, "/even", contents(10 + i, 1024));
    append(*on, "/dir/odd", contents(20 + i, 1024));
  }
  dir("/dir/deeper");
  append(*on, "/dir/deeper/last", contents(3, 3000));
  dir("/many");
  for (char c = 'a'; c < 'a' + 12; ++c) // more entries than the directory's first cluster has
    append(*on, std::string("/many/") + c, contents(static_cast<std::uint32_t>(c), 40));
  append(*on, "/tail", contents(4, 700)); // four clusters, one of them written
  auto tail = on->wait(on->vol.open("/tail"));
  must(tail && on->wait(on->vol.truncate(*tail, 4000)));
  append(*on, "/none", {});
  must(on->wait(on->vol.sync()).has_value());
  // A file that looks like a directory with entries in it.
  const auto at = static_cast<std::ptrdiff_t>(
      on->vol.geometry().cluster_sector(on->vol.geometry().root_cluster) * 512);
  append(*on, "/image", image_bytes(image.begin() + at, image.begin() + at + 1024));
  must(on->wait(on->vol.unmount()).has_value());

  const auto again = std::make_unique<mounted>(image);
  must(again->wait(again->vol.mount(again->dev, again->cache, again->upcase, {.read_only = true}))
           .has_value());
  sample s;
  s.image = image;
  s.geo = again->vol.geometry();
  s.fat = std::size_t{s.geo.fat_offset} * 512;
  surveyor(s, *again).run();
  return s;
}

// Makes the checksum of the entry set at `set` right for the count of entries it claims.
inline void seal(image_bytes& image, std::size_t set) {
  const std::size_t count = std::to_integer<std::size_t>(image[set + 1]) + 1;
  const std::size_t most = std::min(max_set_entries, (image.size() - set) / 32);
  store_le16(&image[set + 2], set_checksum({&image[set], std::min(count, most) * 32}));
}

// Writes `value` into one field of the entry set at `set`.
inline void set_field(image_bytes& image, std::size_t set, std::uint8_t what, std::uint16_t value) {
  std::byte* stream = &image[set + 32];
  switch (what % 7) {
  case 0: // the first cluster
    store_le32(stream + 20, value);
    break;
  case 1: // the size
    store_le64(stream + 24, value);
    break;
  case 2: // the valid size
    store_le64(stream + 8, value);
    break;
  case 3: // NoFatChain
    stream[1] = static_cast<std::byte>(value & 0xff);
    break;
  case 4: // the attributes: a file or a directory
    store_le16(&image[set + 4], value);
    break;
  case 5: // a size past the volume
    store_le64(stream + 24, std::uint64_t{value} << 32 | 1);
    break;
  case 6: // the count of entries that follow
    image[set + 1] = static_cast<std::byte>(value & 0xff);
    break;
  }
}

// Damages `image` as `input` says, five bytes a step, at most 16 steps:
//   a field of an entry set, or all that one set says of its clusters written into another,
//   either with the checksum made right again; a FAT entry; a cluster's bit; or any byte of a
//   directory.
inline void damage(const sample& s, std::span<const std::uint8_t> input, image_bytes& image) {
  for (int step = 0; step < 16 && input.size() >= 5; ++step, input = input.subspan(5)) {
    const std::uint8_t which = input[1], what = input[2];
    const auto value = static_cast<std::uint16_t>(input[3] | input[4] << 8);
    const std::size_t set = s.sets[which % s.sets.size()].at;
    switch (input[0] % 5) {
    case 0:
      set_field(image, set, what, value);
      seal(image, set);
      break;
    case 1: {
      const std::size_t from = s.sets[what % s.sets.size()].at;
      image[set + 33] = image[from + 33];
      std::memmove(&image[set + 40], &image[from + 40], 24);
      seal(image, set);
      break;
    }
    case 2: {
      const std::uint32_t cluster = (which | (what & 3u) << 8) % (s.geo.cluster_count + 2);
      store_le32(&image[s.fat + cluster * 4uz],
                 value >= 0xfff0 ? 0xffff0000u | value : std::uint32_t{value});
      break;
    }
    case 3: {
      const std::uint32_t bit = (which | (what & 3u) << 8) % s.geo.cluster_count;
      image[s.bitmap + bit / 8] ^= std::byte{1} << (bit % 8);
      break;
    }
    case 4: {
      const std::uint32_t cluster = s.dir_heads[which % s.dir_heads.size()];
      const std::size_t at = (what | (input[3] & 3u) << 8) % s.geo.cluster_bytes;
      image[static_cast<std::size_t>(s.geo.cluster_sector(cluster)) * 512 + at] =
          static_cast<std::byte>(input[4]);
      break;
    }
    }
  }
}

// Every file the volume lists, down to the depth of the sample's and a few more; a directory
// reached a second time under the same claim is not listed again.
inline std::vector<found_file> list_files(mounted& on, std::span<const std::byte> damaged) {
  std::vector<found_file> out;
  std::vector<exfat::file> todo{on.vol.root()};
  std::vector<std::tuple<std::uint32_t, std::uint64_t, bool>> seen;
  while (!todo.empty() && seen.size() < 200) {
    const exfat::file dir = todo.back();
    todo.pop_back();
    const std::tuple key{dir.first_cluster, dir.size, dir.contiguous};
    if (std::ranges::find(seen, key) != seen.end())
      continue;
    seen.push_back(key);
    for (const entry_info& entry : on.list(dir)) {
      if (entry.is_dir()) {
        todo.push_back(on.vol.handle(entry));
        continue;
      }
      const std::size_t at = place(entry.slots[0]);
      out.push_back({at, at + 64 <= damaged.size() ? claim_at(damaged, at) : file_claim{},
                     on.read(on.vol.handle(entry), std::min<std::uint64_t>(entry.size, 8192))});
    }
  }
  return out;
}

// Repairs the volume in `image` (damaged; it is written to) and returns the first file that
// the damage left alone and that is gone or changed; nullptr when there is none, or when the
// volume does not mount. A repair that gives up is held to the same.
inline const kept_file* lost_by_repair(const sample& s, image_bytes& image) {
  const image_bytes damaged = image;
  {
    const auto on = std::make_unique<mounted>(image);
    if (!on->mount())
      return nullptr;
    std::vector<std::uint64_t> words(exfat::repair_bitmap_words(on->vol.geometry()));
    (void)on->wait(exfat::repair(on->vol, std::span(words)));
  } // what the device holds counts: the volume is not unmounted
  const auto again = std::make_unique<mounted>(image);
  if (!again->mount())
    return s.files.data(); // it mounted before
  return block::testing::lost_file(s.files, s.image, damaged, list_files(*again, damaged));
}

} // namespace vtr::exfat::fuzzing
