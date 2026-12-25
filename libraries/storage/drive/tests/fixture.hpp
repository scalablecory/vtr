// What the drive tests share: a slot whose card a test changes, with its requests counted and its
// failures chosen; cards with partitions; and calls whose failure is a value to look at.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/testing/testing.hpp>

namespace drive_tests {

using namespace vtr;
using io::testing::thrown;

// A card: what it holds, and whether a write to it is lost when the power goes.
struct card {
  using device = block::memory_device<>;
  explicit card(std::size_t blocks = 4096, block::memory_options how = {})
      : card(std::vector<std::byte>(blocks * how.block_size), how) {}
  explicit card(std::vector<std::byte> bytes, block::memory_options how = {})
      : media(std::move(bytes)), cache(media), log(1u << 20), dev(how, media, cache, log) {
    if (how.volatile_cache)
      std::ranges::copy(media, cache.begin());
  }
  std::span<std::byte> block(std::uint64_t lba) {
    return std::span(media).subspan(lba * dev.geometry().block_size, dev.geometry().block_size);
  }
  // What a program would read now.
  std::vector<std::byte> bytes() const { return dev.geometry().volatile_cache ? cache : media; }

  std::vector<std::byte> media, cache, log;
  device dev;
};

// The reader of cards: an io::block_device that says not_connected without a card, and has to
// look for one before it reads it.
class slot {
public:
  using transfer = task_awaiter<io::completion<std::size_t>>;

  // Another card, or none. The next request finds out.
  void put(card* one) noexcept {
    in_ = one;
    known_ = false;
  }
  void put(card& one) noexcept { put(&one); }

  io::error look_fails{}; // what find_medium() says; none
  bool has_failure = false;
  unsigned looks = 0, reads = 0, writes = 0, flushes = 0;
  [[nodiscard]] unsigned changes() const noexcept { return writes + flushes; }
  // Of the requests from now on, the one of this number fails with `code`, from 1 on; 0: none.
  unsigned fail_at = 0, fail_count = 1;
  io::error code = io::error::io_failure;
  bool failed = false;       // one did
  bool flushes_fail = false; // each
  // A flush fails when these bytes were written since the last one, and how often that was.
  std::string_view never_saved{};
  unsigned not_saved = 0;
  // After the request that failed this card is in its place, and nobody has noticed.
  card* unnoticed = nullptr;
  // The card is pulled out at the request of this number, from 1 on; 0: not.
  unsigned pull_at = 0;

  [[nodiscard]] io::block_geometry geometry() const noexcept {
    io::block_geometry shape{.block_size = 512, .block_count = 0};
    return known_ ? in_->dev.geometry() : shape;
  }
  task<io::result<void>> find_medium(io::cancel_token = {}) {
    ++looks;
    if (has_failure)
      co_return std::unexpected(look_fails);
    if (in_ == nullptr)
      co_return std::unexpected(io::error::not_connected);
    known_ = true;
    co_return io::result<void>{};
  }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    ++reads;
    return transfer(read(lba, count, std::move(buffer), stop, next()));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    ++writes;
    const std::string_view text(reinterpret_cast<const char*>(data.bytes().data()), data.size());
    unsaved_ = unsaved_ || (!never_saved.empty() && text.contains(never_saved));
    return transfer(write(lba, std::move(data), stop, how, next()));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token stop = {}) {
    ++flushes;
    const bool lost = std::exchange(unsaved_, false);
    not_saved += lost;
    return task_awaiter<io::outcome<void>>(empty(stop, next() || flushes_fail || lost));
  }
  bool poll() noexcept { return in_ != nullptr && in_->dev.poll(); }

private:
  bool next() noexcept {
    if (failed && unnoticed != nullptr)
      in_ = std::exchange(unnoticed, nullptr);
    if (pull_at != 0 && --pull_at == 0)
      put(nullptr);
    if (fail_at == 0)
      return false;
    const bool now = fail_at <= 1;
    if (!now)
      --fail_at;
    else if (--fail_count == 0)
      fail_at = 0;
    failed = failed || now;
    return now;
  }
  void answer(bool fails) const {
    if (!known_)
      io::raise_block_failure(io::error::not_connected);
    if (fails && code != io::error::io_failure)
      io::raise_block_failure(code);
    if (fails)
      in_->dev.fail_next(1); // the device's own failure: a flush loses writes
  }
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                                         io::cancel_token stop, bool fails) {
    answer(fails);
    co_return co_await in_->dev.read_blocks(lba, count, std::move(buffer), stop);
  }
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data, io::cancel_token stop,
                                          io::block_write how, bool fails) {
    answer(fails);
    co_return co_await in_->dev.write_blocks(lba, std::move(data), stop, how);
  }
  task<io::outcome<void>> empty(io::cancel_token stop, bool fails) {
    answer(fails);
    co_return co_await in_->dev.flush(stop);
  }

  card* in_ = nullptr;
  bool known_ = false;
  bool unsaved_ = false; // never_saved was written since the last flush
};
static_assert(io::block_device<slot>);

// What a call gave, or what it threw.
template <class T>
struct outcome {
  std::optional<T> value{};
  thrown kind = thrown::none;
  errc code{};
  std::string text{};
  const error_domain* domain = nullptr;
  std::uint16_t detail = 0;
  [[nodiscard]] bool ok() const noexcept { return kind == thrown::none; }
  template <library_error E>
  [[nodiscard]] bool is(E why) const noexcept {
    return !ok() && domain == &domain_of(why) && detail == static_cast<std::uint16_t>(why);
  }
};
struct nothing {};

template <class T>
task<void> watch(task<T> work, auto& out, bool& done) {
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
  done = true;
}

// Runs a call to its end over the source's completions.
template <class T, class Source>
auto run(Source& from, task<T> work) {
  outcome<std::conditional_t<std::is_void_v<T>, nothing, T>> out;
  bool done = false;
  REQUIRE(start_detached(watch(std::move(work), out, done)));
  // Bounded: a call that asks the device again and again fails here.
  for (long polls = 0; !done && polls < 3'000'000 && from.poll(); ++polls) {
  }
  REQUIRE(done);
  return out;
}

// --- file systems ---

// What the tests ask of a file system beside its drive: to put a volume on some blocks, and to
// look at one with the volume's own calls.
struct fat_kit {
  static constexpr const char* name = "fat";
  template <class D>
  using drive = fat::drive<D>;
  using error = fat::error;
  using device = block::legacy::memory_device<>; // the old form until 13j's E9
  using part = block::slice<device>;

  struct volume {
    explicit volume(card& of, std::uint64_t first = 0, std::uint64_t count = 0)
        : bytes(of.bytes()), scratch(1u << 20), log(1u << 20),
          dev({.volatile_cache = false}, bytes, {}, log),
          blocks(dev, first, count == 0 ? dev.geometry().block_count - first : count) {}
    std::vector<std::byte> bytes, scratch, log;
    std::vector<std::byte> sectors = std::vector<std::byte>(8 * 512);
    device dev;
    part blocks;
    fat::volume<part> vol;

    void format(const char* label = "OTHER") {
      REQUIRE(
          run(dev, fat::format(blocks, std::span(sectors), {.label = label})).value->has_value());
    }
    bool mount(bool read_only = false) {
      return run(dev, vol.mount(blocks, sectors, {.read_only = read_only})).value->has_value();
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
      std::vector<std::uint64_t> bits(fat::check_bitmap_words(vol.geometry()));
      const auto report = run(dev, fat::check(vol, std::span(bits)));
      REQUIRE(report.value->has_value());
      return !(*report.value)->clean() + (*report.value)->dirty;
    }
  };
};

inline std::string text_of(const std::optional<std::string_view>& found) {
  return found ? std::string(*found) : "(none)";
}

// A file as a new drive loads it, which knows nothing: "(none)", or what load() threw.
template <class Kit>
std::string loaded(card& from, std::string_view path, drive::options how = {}) {
  slot in;
  in.put(from);
  typename Kit::template drive<slot> look(in, how);
  std::vector<char> memory(100'000);
  const auto got = run(in, look.load(path, std::span(memory)));
  return got.ok() ? text_of(*got.value) : got.text;
}

} // namespace drive_tests
