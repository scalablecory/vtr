// What the fat tests share: a disk (the simulated block device with its
// storage), a mounted volume whose helpers run each operation to completion over the
// device's completions, format, the clean-report check, seeded file contents, and the disk
// sizes for each FAT type.
#pragma once

#include <vtr/block/legacy.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vtr::fat::testing {

using device = block::legacy::memory_device<8, 64>; // the old form until 13j's E9
inline constexpr std::size_t cache_sectors = 16;
using vol_t = fat::volume<device, cache_sectors>;
using small_vol = fat::volume<device, 4>; // the smallest cache a volume takes

// A disk of `blocks` blocks: its media, the device's volatile cache when it has one, and
// the device's write log; `dev` works on the three.
template <class Device>
struct disk_of {
  disk_of(std::size_t blocks, const block::memory_options& o)
      : media(blocks * o.block_size), cache(o.volatile_cache ? media.size() : 0),
        log(512 * std::size_t{o.block_size}), dev(o, media, cache, log) {}
  explicit disk_of(std::size_t blocks, bool volatile_cache = true, std::uint32_t bs = 512)
      : disk_of(blocks, {.block_size = bs, .volatile_cache = volatile_cache}) {}
  explicit disk_of(const std::vector<std::byte>& image, bool volatile_cache = true,
                   std::uint32_t bs = 512)
      : disk_of(image, block::memory_options{.block_size = bs, .volatile_cache = volatile_cache}) {}
  disk_of(const std::vector<std::byte>& image, const block::memory_options& o)
      : media(image), cache(o.volatile_cache ? image.size() : 0),
        log(512 * std::size_t{o.block_size}), dev(o, media, cache, log) {
    if (o.volatile_cache) // into the storage the device already holds
      std::copy(media.begin(), media.end(), cache.begin());
  }
  std::vector<std::byte> media, cache, log;
  Device dev;
};
using disk = disk_of<device>;

template <class T>
task<void> store(task<T> t, std::optional<T>& out) {
  out.emplace(co_await std::move(t));
}

// Called, when set, before each request that a wait()ed operation may make: a test that lets one
// of them fail (fat_step_test).
inline void (*before_request)(device&) = nullptr;

// Runs `t` to completion over the device's completions. Throws what the operation throws, and
// out_of_space when the frame of the start itself is refused.
template <class T>
T wait(device& d, task<T> t) {
  std::optional<T> out;
  struct hook_t : detached_hook {
    bool done = false;
    std::exception_ptr failure;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  hook.on_failure = [](detached_hook* h, std::exception_ptr e) noexcept {
    static_cast<hook_t*>(h)->failure = std::move(e);
  };
  if (before_request)
    before_request(d);
  if (!start_detached(store(std::move(t), out), &hook))
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  // Bounded: an operation that asks the device again and again without end fails here.
  for (long polls = 0; !hook.done && polls < 5'000'000; ++polls) {
    if (before_request)
      before_request(d);
    if (!d.poll())
      break;
  }
  REQUIRE(hook.done);
  if (hook.failure)
    std::rethrow_exception(hook.failure);
  return std::move(*out);
}

// `n` bytes from a generator seeded with `seed`: the same seed gives the same bytes.
inline std::vector<std::byte> pattern(std::uint32_t seed, std::size_t n) {
  std::vector<std::byte> v(n);
  std::uint32_t x = seed * 2654435761u + 1;
  for (auto& b : v) {
    x = x * 1664525u + 1013904223u;
    b = static_cast<std::byte>(x >> 24);
  }
  return v;
}

// A mounted volume with helpers that run each operation to completion.
template <class V = vol_t, class Disk = disk>
struct fs {
  explicit fs(Disk& on) : drive(on), mem(cache_sectors * 4096) {}
  Disk& drive;                // the disk the volume is mounted from
  V vol;                      // the volume under test
  std::vector<std::byte> mem; // the volume's sector cache

  fat::result<void> mount(fat::mount_options o = {}) {
    return wait(drive.dev, vol.mount(drive.dev, mem, o));
  }
  fat::result<void> mount_from_copies() {
    return wait(drive.dev, vol.mount_from_copies(drive.dev, mem));
  }
  // Of a card that is not mounted. Afterwards it is, when this succeeds.
  fat::result<fat::check_report> repair_from_copies() {
    if (auto r = mount_from_copies(); !r)
      return std::unexpected(r.error());
    std::vector<std::uint64_t> bits(fat::repair_bitmap_words(vol.geometry()));
    vol.abandon();
    return wait(drive.dev, fat::repair_from_copies(vol, drive.dev, mem, bits));
  }
  fat::result<void> unmount() { return wait(drive.dev, vol.unmount()); }
  fat::result<void> sync() { return wait(drive.dev, vol.sync()); }
  fat::result<fat::file> open(std::string_view p, fat::open_mode m = {}) {
    return wait(drive.dev, vol.open(p, m));
  }
  fat::result<fat::file> create(std::string_view p) { return open(p, {.create = true}); }
  fat::result<fat::file> mkdir(std::string_view p) { return wait(drive.dev, vol.mkdir(p)); }
  fat::result<void> remove(std::string_view p) { return wait(drive.dev, vol.remove(p)); }
  fat::result<void> rename(std::string_view from, std::string_view to) {
    return wait(drive.dev, vol.rename(from, to));
  }
  fat::result<fat::entry_info> stat(std::string_view p) { return wait(drive.dev, vol.stat(p)); }
  fat::result<void> truncate(fat::file& f, std::uint64_t n) {
    return wait(drive.dev, vol.truncate(f, n));
  }

  fat::result<std::size_t> write(fat::file& f, std::uint64_t at, std::span<const std::byte> data) {
    std::vector<std::byte> copy(data.begin(), data.end());
    lease held = lease::borrow(copy);
    held.commit(static_cast<std::uint32_t>(copy.size()));
    auto r = wait(drive.dev, vol.write(f, at, std::move(held)));
    return r.first;
  }
  // Creates (or truncates) `p` and writes `data`.
  fat::result<void> put(std::string_view p, std::span<const std::byte> data) {
    auto f = open(p, {.create = true, .truncate = true});
    if (!f)
      return std::unexpected(f.error());
    if (data.empty())
      return {};
    auto w = write(*f, 0, data);
    if (!w)
      return std::unexpected(w.error());
    return {};
  }
  fat::result<std::vector<std::byte>> read(fat::file& f, std::uint64_t at, std::size_t n) {
    std::vector<std::byte> buf(n);
    lease held = lease::borrow(buf);
    auto r = wait(drive.dev, vol.read(f, at, std::move(held)));
    if (!r.first)
      return std::unexpected(r.first.error());
    buf.resize(*r.first);
    return buf;
  }
  fat::result<std::vector<std::byte>> get(std::string_view p) {
    auto f = open(p, {.write = false});
    if (!f)
      return std::unexpected(f.error());
    return read(*f, 0, f->size + 16);
  }
  // Names in a directory.
  std::vector<std::string> list(std::string_view p) {
    std::vector<std::string> out;
    auto dir = open(p, {.write = false});
    REQUIRE(dir);
    fat::dir_cursor c = vol.list(*dir);
    for (;;) {
      auto e = wait(drive.dev, vol.next(c));
      if (!e) {
        CHECK(e.error() == fat::error::not_found);
        break;
      }
      out.emplace_back(e->name_view());
    }
    return out;
  }
  fat::check_report check() {
    std::vector<std::uint64_t> bits(fat::check_bitmap_words(vol.geometry()));
    auto r = wait(drive.dev, fat::check(vol, std::span(bits)));
    REQUIRE(r);
    return *r;
  }
};

inline constexpr std::size_t fat12_blocks = 8192;  // 4 MiB
inline constexpr std::size_t fat16_blocks = 40960; // 20 MiB
inline constexpr std::size_t fat32_blocks = 81920; // 40 MiB, one sector a cluster

// On fat16_blocks without a cluster size: one sector, not format's own choice, so that small
// files have chains of several clusters.
inline fat::result<fat::layout> format(disk& d, fat::format_options o = {}) {
  if (o.sectors_per_cluster == 0 && d.media.size() == fat16_blocks * 512)
    o.sectors_per_cluster = 1;
  std::vector<std::byte> scratch(64 * 512);
  return wait(d.dev, fat::format(d.dev, std::span(scratch), o));
}

inline void expect_clean(const fat::check_report& r) {
  CHECK(r.clean());
  CHECK_EQ(r.bad_chains, 0u);
  CHECK_EQ(r.cross_links, 0u);
  CHECK_EQ(r.size_mismatches, 0u);
  CHECK_EQ(r.lost_clusters, 0u);
  CHECK_EQ(r.orphan_lfns, 0u);
  CHECK_EQ(r.fat_copy_mismatches, 0u);
  CHECK_EQ(r.bad_dot_entries, 0u);
  CHECK(!r.fsinfo_stale);
}

// Whether a read succeeded with exactly `want`.
inline bool same(const fat::result<std::vector<std::byte>>& got, std::span<const std::byte> want) {
  return got && got->size() == want.size() && std::equal(want.begin(), want.end(), got->begin());
}

inline fat::format_options fat32_options() {
  return {.type = fat::format_options::type_choice::fat32, .sectors_per_cluster = 1};
}

} // namespace vtr::fat::testing
