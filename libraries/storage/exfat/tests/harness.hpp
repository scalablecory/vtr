// What exfat_test and exfat_check_test share: a disk (the simulated block device with its
// storage), a mounted volume whose helpers run each operation to completion over the
// device's completions, format, the clean-report check, seeded file contents, the disk
// sizes, and the offset of an entry in the media.
#pragma once

#include <vtr/block/legacy.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vtr::exfat::testing {

using device = block::legacy::memory_device<8, 64>; // the old form until 13j's E9
inline constexpr std::size_t cache_sectors = 16;
using vol_t = exfat::volume<device, cache_sectors>;
using small_vol = exfat::volume<device, 4>; // the smallest cache a volume takes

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
    if (o.volatile_cache)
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
// of them fail (exfat_step_test).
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
  explicit fs(Disk& on) : drive(on), mem(cache_sectors * 4096), room(exfat::upcase_room) {}
  Disk& drive;                     // the disk the volume is mounted from
  V vol;                           // the volume under test
  std::vector<std::byte> mem;      // the volume's sector cache
  std::vector<std::uint32_t> room; // its up-case table

  exfat::result<void> mount(exfat::mount_options o = {}) {
    return wait(drive.dev, vol.mount(drive.dev, mem, room, o));
  }
  exfat::result<void> mount_from_copies() {
    return wait(drive.dev, vol.mount_from_copies(drive.dev, mem, room));
  }
  exfat::result<void> unmount() { return wait(drive.dev, vol.unmount()); }
  exfat::result<void> sync() { return wait(drive.dev, vol.sync()); }
  exfat::result<exfat::file> open(std::string_view p, exfat::open_mode m = {}) {
    return wait(drive.dev, vol.open(p, m));
  }
  exfat::result<exfat::file> create(std::string_view p) { return open(p, {.create = true}); }
  exfat::result<exfat::file> mkdir(std::string_view p) { return wait(drive.dev, vol.mkdir(p)); }
  exfat::result<void> remove(std::string_view p) { return wait(drive.dev, vol.remove(p)); }
  exfat::result<void> rename(std::string_view a, std::string_view b) {
    return wait(drive.dev, vol.rename(a, b));
  }
  exfat::result<exfat::entry_info> stat(std::string_view p) { return wait(drive.dev, vol.stat(p)); }
  exfat::result<void> truncate(exfat::file& f, std::uint64_t n) {
    return wait(drive.dev, vol.truncate(f, n));
  }
  exfat::result<std::size_t> write(exfat::file& f, std::uint64_t at,
                                   std::span<const std::byte> data) {
    std::vector<std::byte> copy(data.begin(), data.end());
    lease held = lease::borrow(copy);
    held.commit(static_cast<std::uint32_t>(copy.size()));
    auto r = wait(drive.dev, vol.write(f, at, std::move(held)));
    return r.first;
  }
  // Creates (or truncates) `p` and writes `data`.
  exfat::result<void> put(std::string_view p, std::span<const std::byte> data) {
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
  exfat::result<std::vector<std::byte>> read(exfat::file& f, std::uint64_t at, std::size_t n) {
    std::vector<std::byte> buf(n);
    lease held = lease::borrow(buf);
    auto r = wait(drive.dev, vol.read(f, at, std::move(held)));
    if (!r.first)
      return std::unexpected(r.first.error());
    buf.resize(*r.first);
    return buf;
  }
  exfat::result<std::vector<std::byte>> get(std::string_view p) {
    auto f = open(p, {.write = false});
    if (!f)
      return std::unexpected(f.error());
    return read(*f, 0, static_cast<std::size_t>(f->size) + 16);
  }
  std::vector<std::string> list(std::string_view p) {
    std::vector<std::string> out;
    auto dir = open(p, {.write = false});
    REQUIRE(dir);
    exfat::dir_cursor c = vol.list(*dir);
    for (;;) {
      auto e = wait(drive.dev, vol.next(c));
      if (!e) {
        CHECK(e.error() == exfat::error::not_found);
        break;
      }
      out.emplace_back(e->name_view());
    }
    return out;
  }
  exfat::check_report check() {
    std::vector<std::uint64_t> bits(exfat::check_bitmap_words(vol.geometry()));
    auto r = wait(drive.dev, exfat::check(vol, std::span(bits)));
    REQUIRE(r);
    return *r;
  }
  exfat::result<exfat::check_report> repair(exfat::repair_report* out = nullptr,
                                            std::span<exfat::repair_note> notes = {}) {
    std::vector<std::uint64_t> bits(exfat::repair_bitmap_words(vol.geometry()));
    return wait(drive.dev, exfat::repair(vol, std::span(bits), out, notes));
  }
  // Of a card that is not mounted. Afterwards it is, when this succeeds.
  exfat::result<exfat::check_report> repair_from_copies() {
    if (auto r = mount_from_copies(); !r)
      return std::unexpected(r.error());
    std::vector<std::uint64_t> bits(exfat::repair_bitmap_words(vol.geometry()));
    vol.abandon();
    return wait(drive.dev, exfat::repair_from_copies(vol, drive.dev, mem, room, bits));
  }
};

inline exfat::result<exfat::layout> format(disk& d, exfat::format_options o = {}) {
  std::vector<std::byte> scratch(64 * 512);
  return wait(d.dev, exfat::format(d.dev, std::span(scratch), o));
}

inline void expect_clean(const exfat::check_report& r) {
  CHECK(r.clean());
  CHECK_EQ(r.bad_boot_regions, 0u);
  CHECK_EQ(r.bad_sets, 0u);
  CHECK_EQ(r.orphan_entries, 0u);
  CHECK_EQ(r.bad_hashes, 0u);
  CHECK_EQ(r.bad_chains, 0u);
  CHECK_EQ(r.cross_links, 0u);
  CHECK_EQ(r.size_mismatches, 0u);
  CHECK_EQ(r.unallocated_in_use, 0u);
  CHECK_EQ(r.lost_clusters, 0u);
  CHECK_EQ(r.invalid_directories, 0u);
}

inline std::span<const std::byte> text(const char* s) {
  return std::as_bytes(std::span(s, std::strlen(s)));
}
inline bool same(const exfat::result<std::vector<std::byte>>& got,
                 std::span<const std::byte> want) {
  return got && got->size() == want.size() && std::equal(want.begin(), want.end(), got->begin());
}

inline constexpr std::size_t small_blocks = 4096; // 2 MiB
inline constexpr std::size_t mid_blocks = 16384;  // 8 MiB

inline exfat::format_options tiny_clusters() { return {.sectors_per_cluster = 1}; }

// Byte offset of entry `k` of a file's entry set in the media.
inline std::size_t entry_offset(const exfat::entry_info& e, std::size_t k = 0) {
  return static_cast<std::size_t>(e.slots[k].lba) * 512 + e.slots[k].offset;
}

} // namespace vtr::exfat::testing
