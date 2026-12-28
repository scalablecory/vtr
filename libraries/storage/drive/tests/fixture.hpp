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
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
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
  // Another card, with which the next requests go on as if nothing had been.
  void swap_unnoticed(card& one) noexcept { in_ = &one; }

  io::error look_fails{}; // what find_medium() says; none
  bool has_failure = false;
  unsigned looks = 0, reads = 0, writes = 0, flushes = 0;
  [[nodiscard]] unsigned changes() const noexcept { return writes + flushes; }
  // Of the requests from now on, the one of this number fails with `code`, from 1 on; 0: none.
  unsigned fail_at = 0, fail_count = 1;
  io::error code = io::error::io_failure;
  io::error no_card = io::error::not_connected; // of a request before find_medium() found one
  bool failed = false;                          // one did
  bool flushes_fail = false;                    // each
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
  // `lba`: the request's first block, which the card has. A request for one that no card has is
  // refused before the card fails anything, and its failure would then be a later request's.
  void answer(bool fails, std::uint64_t lba = 0) const {
    if (!known_)
      io::raise_block_failure(no_card);
    if (fails && code != io::error::io_failure)
      io::raise_block_failure(code);
    if (fails && lba < in_->dev.geometry().block_count)
      in_->dev.fail_next(1); // the device's own failure: a flush loses writes
  }
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                                         io::cancel_token stop, bool fails) {
    answer(fails, lba);
    co_return co_await in_->dev.read_blocks(lba, count, std::move(buffer), stop);
  }
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data, io::cancel_token stop,
                                          io::block_write how, bool fails) {
    answer(fails, lba);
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

} // namespace drive_tests
