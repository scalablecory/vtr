// The file system of a drive test. Each test is built twice, for FAT and with DRIVE_TESTS_EXFAT
// for exFAT (CMakeLists.txt), and asks for what differs here.
#pragma once

#include "fixture.hpp"

#include <vtr/block/legacy.hpp>
#include <vtr/block/slice.hpp>
#if defined(DRIVE_TESTS_EXFAT)
#include <vtr/exfat/drive.hpp>
#else
#include <vtr/fat/drive.hpp>
#endif

namespace drive_tests {

struct kit {
#if defined(DRIVE_TESTS_EXFAT)
  static constexpr bool is_exfat = true;
  template <class D>
  using drive = exfat::drive<D>;
  template <class D, class Clock>
  using dated_drive = exfat::drive<D, Clock>;
  using system = exfat::drive_system;
#else
  static constexpr bool is_exfat = false;
  template <class D>
  using drive = fat::drive<D>;
  template <class D, class Clock>
  using dated_drive = fat::drive<D, fat::all_letters, Clock>;
  using system = fat::drive_system<>;
#endif
  using error = system::error;
};
using test_drive = kit::drive<slot>;

// A clock that a test sets. It begins at half past eight and ten seconds (UTC), six days before a
// new year.
struct set_clock {
  std::uint64_t now = 1'798'273'810'000;
  std::uint64_t unix_ms() const noexcept { return now; }
};
using dated_drive = kit::dated_drive<slot, set_clock>;

// A volume on some blocks of a card, looked at and changed with the volume's own calls and
// without a drive. It works on a copy of the card's bytes, `bytes`.
struct bare_volume {
  using device = block::legacy::memory_device<>; // the old form until 13j's E9
  using part = block::slice<device>;

  explicit bare_volume(card& of, std::uint64_t first = 0, std::uint64_t count = 0)
      : bytes(of.bytes()), scratch(1u << 20), log(1u << 20),
        dev({.volatile_cache = false}, bytes, {}, log),
        blocks(dev, first, count == 0 ? dev.geometry().block_count - first : count) {}
  std::vector<std::byte> bytes, scratch, log;
  std::vector<std::byte> memory = std::vector<std::byte>(kit::system::memory(512));
  device dev;
  part blocks;
  kit::system::volume<part> vol;

  void format(const char* label = "OTHER") {
    REQUIRE(run(dev, kit::system::format(blocks, memory, {.label = label})).value->has_value());
  }
  bool mount(bool read_only = false) {
    auto mounting = kit::system::mount(vol, blocks, memory, read_only, false);
    return run(dev, std::move(mounting)).value->has_value();
  }
  bool unmount() { return run(dev, vol.unmount()).value->has_value(); }
  void put(std::string_view path, std::string_view text) {
    auto file = run(dev, vol.open(path, {.create = true, .truncate = true}));
    REQUIRE(file.value->has_value());
    std::vector<std::byte> copy(text.size());
    std::ranges::copy(std::as_bytes(std::span(text)), copy.begin());
    lease data = lease::borrow(copy);
    data.commit(static_cast<std::uint32_t>(copy.size()));
    if (!text.empty())
      REQUIRE(run(dev, vol.write(**file.value, 0, std::move(data))).value->first.has_value());
    REQUIRE(run(dev, vol.sync()).value->has_value());
  }
  std::vector<std::string> names() {
    std::vector<std::string> all;
    auto place = vol.list(vol.root());
    for (;;) {
      const auto entry = run(dev, vol.next(place));
      if (!entry.value->has_value())
        return all;
      all.emplace_back((*entry.value)->name_view());
    }
  }
  // How many things are wrong with it, a mark among them.
  unsigned faults() {
    std::vector<std::uint64_t> bits(kit::system::repair_words(vol.geometry()));
    const auto report = run(dev, check(vol, std::span(bits))); // the file system's
    REQUIRE(report.value->has_value());
    return !(*report.value)->clean() + (*report.value)->dirty;
  }
};

inline std::string text_of(const std::optional<std::string_view>& found) {
  return found ? std::string(*found) : "(none)";
}

// A file as a new drive loads it, which knows nothing: "(none)", or what load() threw.
inline std::string loaded(card& from, std::string_view path, drive::options how = {}) {
  slot in;
  in.put(from);
  test_drive look(in, how);
  std::vector<char> memory(100'000);
  const auto got = run(in, look.load(path, std::span(memory)));
  return got.ok() ? text_of(*got.value) : got.text;
}

} // namespace drive_tests
