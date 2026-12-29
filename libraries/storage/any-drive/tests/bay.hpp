// A bay that takes disks of any size: only the blocks that were written take memory. It tells of a
// disk that is put in, counts the requests, and can refuse one. Also a loop on the virtual clock.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace any_drive_tests {

using namespace vtr;
using io::testing::thrown;

struct disk {
  static constexpr std::size_t block_size = 512;
  using block = std::array<std::byte, block_size>;
  std::uint64_t blocks = 4096;
  std::map<std::uint64_t, block> written{};
  bool operator==(const disk&) const = default;

  // Puts another disk's blocks here, from `first` on.
  void put(const disk& other, std::uint64_t first) {
    for (const auto& [at, bytes] : other.written)
      written[first + at] = bytes;
  }
};

class bay {
public:
  using transfer = task_awaiter<io::completion<std::size_t>>;
  explicit bay(exec::executor& on) noexcept : timers_(&on) {}
  bay(const bay&) = delete;
  bay& operator=(const bay&) = delete;

  void put(disk& one) noexcept {
    in_ = &one;
    known_ = false;
    sign_ = 2 * ++inserted_ + 1;
  }
  void pull() noexcept {
    in_ = nullptr;
    known_ = false;
  }
  unsigned reads = 0, writes = 0, flushes = 0;
  unsigned fail_at = 0; // the request from now on that fails; 0: none
  unsigned pull_at = 0; // the request from now on at which the disk is pulled; 0: none
  bool slow = false;    // a read takes a millisecond; else each request ends at once
  std::uint64_t lost = ~std::uint64_t{0}; // no read of this block succeeds until it is written

  [[nodiscard]] std::optional<std::uint32_t> medium_sign() const noexcept {
    return in_ != nullptr ? sign_ : 0;
  }
  [[nodiscard]] exec::executor& timers() const noexcept { return *timers_; }
  [[nodiscard]] io::block_geometry geometry() const noexcept {
    return {.block_size = disk::block_size, .block_count = known_ ? in_->blocks : 0};
  }
  task<io::result<void>> find_medium(io::cancel_token = {}) {
    if (in_ == nullptr)
      co_return std::unexpected(io::error::not_connected);
    known_ = true;
    co_return io::result<void>{};
  }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token = {}) {
    ++reads;
    return transfer(read(lba, count, std::move(buffer)));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token = {},
                        io::block_write = io::block_write::none) {
    ++writes;
    return transfer(write(lba, std::move(data)));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token = {}) {
    ++flushes;
    return task_awaiter<io::outcome<void>>(empty());
  }

private:
  void answer(std::uint64_t lba, std::uint64_t count) {
    if (pull_at != 0 && --pull_at == 0)
      pull();
    if (!known_)
      io::raise_block_failure(io::error::not_connected);
    if (fail_at != 0 && --fail_at == 0)
      io::raise_block_failure(io::error::io_failure);
    if (lba >= in_->blocks || count > in_->blocks - lba)
      io::raise_block_failure(io::error::invalid_argument);
  }
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count,
                                         vtr::lease buffer) {
    // GCC without optimization goes one deeper into the stack with each await that ends at once,
    // and a call that erases a disk reads and writes thousands of times.
    if (slow)
      (void)co_await timers_->sleep_for(time::milliseconds(1));
    else if (reads % 64 == 0)
      co_await timers_->yield();
    answer(lba, count);
    if (lost >= lba && lost - lba < count)
      io::raise_block_failure(io::error::io_failure);
    const std::span<std::byte> into = buffer.append(count * disk::block_size);
    for (std::uint32_t i = 0; i < count; ++i) {
      const auto found = in_->written.find(lba + i);
      std::byte* const out = into.data() + i * disk::block_size;
      if (found == in_->written.end())
        std::memset(out, 0, disk::block_size);
      else
        std::memcpy(out, found->second.data(), disk::block_size);
    }
    co_return io::completion<std::size_t>{into.size(), std::move(buffer)};
  }
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data) {
    if (writes % 64 == 0) // as read()
      co_await timers_->yield();
    const std::span<const std::byte> from = data.bytes();
    answer(lba, from.size() / disk::block_size);
    if (lost >= lba && lost - lba < from.size() / disk::block_size)
      lost = ~std::uint64_t{0};
    for (std::size_t i = 0; i < from.size() / disk::block_size; ++i)
      std::memcpy(in_->written[lba + i].data(), from.data() + i * disk::block_size,
                  disk::block_size);
    co_return io::completion<std::size_t>{from.size(), std::move(data)};
  }
  task<io::outcome<void>> empty() {
    answer(0, 1);
    co_return io::outcome<void>{};
  }

  exec::executor* timers_;
  disk* in_ = nullptr;
  bool known_ = false;
  std::uint32_t inserted_ = 0, sign_ = 0;
};
static_assert(io::block_device<bay>);

struct nothing {};
template <class T>
struct outcome {
  std::optional<T> value{};
  bool done = false;
  thrown kind = thrown::none;
  errc code{};
  std::string text{};
  const error_domain* domain = nullptr;
  std::uint16_t detail = 0;
  [[nodiscard]] bool ok() const noexcept { return done && kind == thrown::none; }
  template <library_error E>
  [[nodiscard]] bool is(E why) const noexcept {
    return kind != thrown::none && domain == &domain_of(why) &&
           detail == static_cast<std::uint16_t>(why);
  }
};
template <class T>
using outcome_of = outcome<std::conditional_t<std::is_void_v<T>, nothing, T>>;

template <class T>
task<void> watch(task<T> work, outcome_of<T>& out) {
  try {
    if constexpr (std::is_void_v<T>) {
      co_await std::move(work);
      out.value.emplace();
    } else {
      out.value.emplace(co_await std::move(work));
    }
  } catch (const vtr::failure& e) {
    out.kind = io::testing::kind_of(e);
    out.code = e.code();
    out.text = e.what();
    out.domain = e.domain();
    out.detail = e.detail();
  }
  out.done = true;
}

// A bay, and time.
struct place {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor loop{time::clock_ref(clock)};
  bay in{loop};

  // Everything that happens in `ms` milliseconds.
  void go(int ms) {
    const time::instant end = world.now() + time::milliseconds(ms);
    for (;;) {
      bool any = loop.fire_timers() > 0;
      any |= loop.run_ready(64) > 0;
      if (any)
        continue;
      const time::instant next = loop.next_timer();
      if (next > end)
        break;
      world.wait(next);
    }
    world.wait(end);
  }
  template <class T>
  outcome_of<T> run(task<T> work) {
    outcome_of<T> out;
    REQUIRE(start_detached(watch(std::move(work), out)));
    while (!out.done && loop.run_ready(1) > 0) {
    }
    REQUIRE(out.done); // the bay answers at once, or in its next turn
    return out;
  }
};

// A file as the drive of one file system reads it: "(none)", or what was thrown.
template <class Drive>
std::string loaded(disk& from, std::string_view path) {
  place look;
  look.in.put(from);
  Drive on(look.in);
  std::array<char, 200> memory;
  const auto got = look.run(on.load(path, std::span<char>(memory)));
  if (!got.ok())
    return got.text;
  return *got.value ? std::string(**got.value) : "(none)";
}
inline std::string on_fat(disk& from, std::string_view path) {
  return loaded<fat::drive<bay>>(from, path);
}
inline std::string on_exfat(disk& from, std::string_view path) {
  return loaded<exfat::drive<bay>>(from, path);
}

// A disk with one volume and no partitions, and a file on it.
template <class Drive>
disk made(std::string_view path = {}, std::uint64_t blocks = 4096) {
  disk one{.blocks = blocks};
  place shop;
  shop.in.put(one);
  Drive on(shop.in);
  REQUIRE(shop.run(on.erase_and_format()).ok());
  if (!path.empty())
    REQUIRE(shop.run(on.append(path, "old\n")).ok());
  return one;
}
inline disk fat_disk(std::string_view path = {}) { return made<fat::drive<bay>>(path); }
inline disk exfat_disk(std::string_view path = {}) { return made<exfat::drive<bay>>(path); }

inline constexpr std::uint8_t fat_type = 0x06, exfat_type = 0x07;
struct part {
  std::uint8_t type;
  const disk* volume;
};
// A disk with a partition for each volume, from block 2048 on, each of 4096 blocks.
template <std::size_t Count>
disk divided(const std::array<part, Count>& parts, std::uint64_t blocks = 32768) {
  disk whole{.blocks = blocks};
  std::array<partition::mbr_entry, Count> entries;
  for (std::size_t i = 0; i < Count; ++i) {
    const auto first = static_cast<std::uint32_t>(2048 + i * 4096);
    entries[i] = {.type = parts[i].type, .first = first, .count = 4096};
    if (parts[i].volume != nullptr)
      whole.put(*parts[i].volume, first);
  }
  REQUIRE(partition::build_mbr(std::span(whole.written[0]), entries, 0x6a7e));
  return whole;
}

} // namespace any_drive_tests
