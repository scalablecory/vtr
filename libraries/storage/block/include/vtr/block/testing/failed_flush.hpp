// Whether a file system tells the truth after a write or a flush that failed (decision 0241):
// what it calls saved is on the disk when the power goes, and while it takes writes the disk
// itself says that it was not unmounted.
//
// The disk is a memory device that loses writes in a failed flush and goes on showing them
// until the power goes. A sweep fails each write and flush of a change in turn, acts as a
// program would, cuts the power, and looks. It returns what went wrong, "" for nothing.
//
// `Case` is the file system's: `disk` (made of an image and memory_options; its `dev` a
// failing_device), `volume` (a mounted volume with mount, unmount, sync, put, get, open, write,
// truncate, mkdir, remove, list, repair and sound, which run to completion; `vol` is the volume
// itself), `error`, `renames`, and image(), which has /keep, /d/f, /d/x0 and /d/x1 with the
// contents() below.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/block/testing/kept_files.hpp>

namespace vtr::block::testing {

// A device whose writes and flushes fail when a test says so. A failed one is the device's own.
template <class Device>
class failing_device : public Device {
public:
  using Device::Device;

  // Of the writes and flushes from now on, the one of this number fails, from 1 on; 0: none.
  void fail_request(unsigned number) noexcept {
    left_ = number;
    failed_ = false;
  }
  [[nodiscard]] bool request_failed() const noexcept { return failed_; }
  void fail_flushes(bool all) noexcept { flushes_fail_ = all; }

  auto write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                    io::block_write option = io::block_write::none) {
    count(false);
    return Device::write_blocks(lba, std::move(data), stop, option);
  }
  auto flush(io::cancel_token stop = {}) {
    count(true);
    return Device::flush(stop);
  }

private:
  void count(bool flush) noexcept {
    const bool this_one = left_ != 0 && --left_ == 0;
    failed_ = failed_ || this_one;
    if (this_one || (flush && flushes_fail_))
      Device::fail_next(1);
  }
  unsigned left_ = 0;
  bool failed_ = false, flushes_fail_ = false;
};

// The first sector of 512 bytes in `image` that has `name` in it, repeated over its whole size:
// a disk whose every free cluster held a directory once. A volume formatted on it shows whether
// a new directory's cluster is emptied before anything names it.
inline std::vector<std::byte> old_directories(const std::vector<std::byte>& image,
                                              std::string_view name) {
  std::vector<std::byte> all(image.size());
  const auto bytes = std::as_bytes(std::span(name));
  const auto at = std::search(image.begin(), image.end(), bytes.begin(), bytes.end());
  if (at == image.end())
    return {};
  const auto sector = static_cast<std::size_t>(at - image.begin()) / 512 * 512;
  for (std::size_t to = 0; to < all.size(); to += 512)
    std::copy_n(image.begin() + static_cast<std::ptrdiff_t>(sector), 512,
                all.begin() + static_cast<std::ptrdiff_t>(to));
  return all;
}

// Something a program does to a volume. It can be done again after it failed at any point, from
// what the program has in memory.
template <class Case>
struct volume_change {
  const char* name;
  bool (*make)(typename Case::volume&);
};

template <class Case>
std::vector<volume_change<Case>> volume_changes() {
  using volume = typename Case::volume;
  using error = typename Case::error;
  std::vector<volume_change<Case>> all{
      {"a small file", [](volume& f) { return f.put("/small", contents(21, 700)).has_value(); }},
      {"a large file", [](volume& f) { return f.put("/large", contents(22, 6000)).has_value(); }},
      {"an append",
       [](volume& f) {
         auto h = f.open("/d/f");
         return h && f.write(*h, 3000, contents(23, 2000));
       }},
      {"an overwrite",
       [](volume& f) {
         auto h = f.open("/d/f");
         return h && f.write(*h, 0, contents(24, 3000));
       }},
      {"a shrinking truncate",
       [](volume& f) {
         auto h = f.open("/d/f");
         return h && f.truncate(*h, 700);
       }},
      {"a remove",
       [](volume& f) {
         const auto r = f.remove("/d/x0");
         return r || r.error() == error::not_found;
       }},
      {"a directory that grows",
       [](volume& f) {
         return f.put("/d/" + std::string(120, 'n'), contents(28, 700)).has_value();
       }},
      {"a directory", [](volume& f) {
         const auto r = f.mkdir("/new");
         return (r || r.error() == error::exists) && f.put("/new/file", contents(25, 700));
       }}};
  if constexpr (Case::renames)
    all.push_back({"a rename", [](volume& f) {
                     const auto r = f.rename("/d/f", "/moved");
                     return r || (r.error() == error::not_found && f.open("/moved"));
                   }});
  return all;
}

// What a program does until a change is saved: sync again after io, the way out after
// writes_lost, a repair when the volume asks for one. False when the disk is gone.
template <class Case>
bool save(typename Case::volume& on, const volume_change<Case>& change) {
  for (int tries = 0; tries < 5; ++tries) {
    if (on.vol.writes_lost())
      on.vol.abandon();
    if (!on.vol.mounted() && !on.mount())
      continue;
    if (on.vol.needs_repair() && !on.repair())
      continue;
    if (change.make(on) && on.sync())
      return true;
  }
  return false;
}

// Every name on the volume, with its file's bytes.
template <class Case>
std::vector<std::pair<std::string, std::vector<std::byte>>> all_of(typename Case::volume& on,
                                                                   const std::string& below = "/") {
  std::vector<std::pair<std::string, std::vector<std::byte>>> all;
  for (const std::string& name : on.list(below)) {
    const std::string path = below + name;
    auto bytes = on.get(path);
    all.emplace_back(path, bytes ? *bytes : std::vector<std::byte>{});
    if (!bytes)
      for (auto& inner : all_of<Case>(on, path + "/"))
        all.push_back(std::move(inner));
  }
  return all;
}

// Mounts what a power cut left, repaired if it asks for that. False, with a word in `trouble`,
// when it does not mount, is not sound, or has lost what was not being changed.
template <class Case>
bool sound_after(typename Case::volume& on, std::string& trouble) {
  const auto has = [&](const char* path, std::uint32_t seed, std::size_t size) {
    const auto got = on.get(path);
    return got && *got == contents(seed, size);
  };
  const char* wrong = !on.mount()                                       ? "does not mount"
                      : on.vol.needs_repair() && !on.repair()           ? "is not repaired"
                      : !on.sound()                                     ? "is not sound"
                      : !has("/keep", 2, 5000) || !has("/d/x1", 4, 700) ? "lost another file"
                                                                        : nullptr;
  if (wrong != nullptr)
    trouble += wrong;
  return wrong == nullptr;
}

// What a sweep saw.
struct failure_counts {
  int runs = 0, by_sync = 0, by_mount = 0; // how the volume came back
  std::string trouble;                     // the first few that went wrong
  void wrong(const char* change, unsigned request, const std::string& what) {
    if (!what.empty() && trouble.size() < 300)
      trouble += std::string(change) + ", request " + std::to_string(request) + ": " + what + "; ";
  }
};

// Fails each request of each change in turn, on `draws` disks that lose other writes. When the
// program has saved the change, the power goes, with every write that no flush made safe.
template <class Case>
failure_counts saved_is_on_the_disk(const std::vector<std::byte>& image, unsigned draws) {
  failure_counts t;
  for (const auto& change : volume_changes<Case>())
    for (unsigned draw = 0; draw < draws; ++draw)
      for (unsigned n = 1;; ++n) {
        typename Case::disk d(image, {.seed = draw * 97ull + n});
        typename Case::volume f(d);
        must(f.mount().has_value() && f.put("/early", contents(26, 300)).has_value());
        d.dev.fail_request(n);
        const bool whole = change.make(f) && f.sync().has_value();
        if (!d.dev.request_failed())
          break;
        ++t.runs;
        ++(f.vol.writes_lost() ? t.by_mount : t.by_sync);
        if (whole)
          t.wrong(change.name, n, "a failed request was not reported");
        if (!save<Case>(f, change)) {
          t.wrong(change.name, n, "could not be saved");
          continue;
        }
        const auto saved = all_of<Case>(f);
        d.dev.power_cut(lose_every_unflushed_write);
        d.dev.power_on();
        typename Case::volume after(d);
        std::string trouble;
        if (sound_after<Case>(after, trouble) && all_of<Case>(after) != saved)
          trouble = "what was called saved is lost";
        t.wrong(change.name, n, trouble);
      }
  return t;
}

// The same, but the power goes at each write that the program makes after the failure.
template <class Case>
failure_counts power_cut_in_the_next_try(const std::vector<std::byte>& image, unsigned draws) {
  failure_counts t;
  for (const auto& change : volume_changes<Case>())
    for (unsigned n = 1;; ++n) {
      bool failed = true;
      for (unsigned cut = 1, draw = 0;; draw = (draw + 1) % draws, cut += draw == 0) {
        typename Case::disk d(image, {.seed = draw * 97ull + n});
        typename Case::volume f(d);
        must(f.mount().has_value());
        d.dev.fail_request(n);
        (void)(change.make(f) && f.sync());
        failed = d.dev.request_failed();
        if (!failed)
          break;
        d.dev.cut_power_after_writes(cut, {.seed = draw * 31ull + cut});
        (void)save<Case>(f, change);
        if (d.dev.powered())
          break;
        ++t.runs;
        d.dev.power_on();
        typename Case::volume after(d);
        std::string trouble;
        if (sound_after<Case>(after, trouble) && !after.open("/d/f") && !after.open("/moved"))
          trouble = "neither name of a renamed file is left";
        t.wrong(change.name, n, trouble);
      }
      if (!failed)
        break;
    }
  return t;
}

// Fails each request of an unmount. The program then goes on writing if it may, and the power
// goes: a volume that took a write must ask for a repair. One that did not is unmounted again.
template <class Case>
failure_counts unmount_fails(const std::vector<std::byte>& image, unsigned draws) {
  using error = typename Case::error;
  failure_counts t;
  for (unsigned draw = 0; draw < draws; ++draw)
    for (unsigned n = 1;; ++n) {
      typename Case::disk d(image, {.seed = draw * 97ull + n});
      typename Case::volume f(d);
      must(f.mount().has_value() && f.put("/small", contents(21, 700)).has_value());
      d.dev.fail_request(n);
      const auto ended = f.unmount();
      if (!d.dev.request_failed())
        break;
      ++t.runs;
      std::string trouble;
      if (ended || !f.vol.mounted())
        trouble = "a failed unmount was not reported; ";
      const auto more = f.put("/more", contents(27, 700));
      const bool goes_on = more || f.vol.writes_lost();
      ++(goes_on ? t.by_sync : t.by_mount);
      if (!goes_on && (more.error() != error::read_only || f.repair() || !f.unmount()))
        trouble += "is neither written to nor unmounted; ";
      if (more)
        (void)f.sync();
      d.dev.power_cut({.seed = draw * 31ull + n});
      d.dev.power_on();
      typename Case::volume after(d);
      if (!after.mount() || after.vol.needs_repair() != goes_on)
        trouble += goes_on ? "was written to, and calls itself clean" : "asks for a repair";
      t.wrong("unmount", n, trouble);
    }
  return t;
}

// Fails each request of a mount. The program mounts again, repairs if it is asked to, and
// writes; then the power goes, and the volume must ask for a repair.
template <class Case>
failure_counts mount_fails(const std::vector<std::byte>& image, unsigned draws) {
  failure_counts t;
  for (unsigned draw = 0; draw < draws; ++draw)
    for (unsigned n = 1;; ++n) {
      typename Case::disk d(image, {.seed = draw * 97ull + n});
      typename Case::volume f(d);
      d.dev.fail_request(n);
      const auto mounted = f.mount();
      if (!d.dev.request_failed())
        break;
      ++t.runs;
      std::string trouble;
      if (mounted)
        trouble = "a failed mount was not reported; ";
      must(f.mount().has_value());
      ++(f.vol.needs_repair() ? t.by_mount : t.by_sync);
      if (f.vol.needs_repair() && !f.repair())
        trouble += "is not repaired; ";
      if (!f.put("/more", contents(27, 700)))
        trouble += "takes no file; ";
      d.dev.power_cut(lose_every_unflushed_write);
      d.dev.power_on();
      typename Case::volume after(d);
      if (!after.mount() || !after.vol.needs_repair())
        trouble += "was written to, and calls itself clean";
      t.wrong("mount", n, trouble);
    }
  return t;
}

} // namespace vtr::block::testing
