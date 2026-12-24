// What each operation on a volume costs: the memory of its coroutine frames, and its requests
// to the card.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>
#include <vtr/allocators/pool.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>

namespace exfat = vtr::exfat;
namespace buckets = vtr::alloc::buckets;
using vtr::alloc::default_pool;
using vtr::testing::counting_frames;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = exfat::volume<card_type>;

namespace {

// Empties the free lists of the default pool, and returns the bytes that were in them. After
// an operation those are the blocks it used, at most so many at once.
std::size_t take_free_blocks() {
  std::size_t bytes = 0;
  for (std::size_t bucket = 0; bucket < buckets::count; ++bucket)
    for (;;) {
      const auto made = default_pool::stats().carved;
      if (default_pool::allocate(buckets::size(bucket)) == nullptr ||
          default_pool::stats().carved != made) // a new block: the list was empty
        break;
      bytes += buckets::size(bucket);
    }
  return bytes;
}

struct bench {
  std::vector<std::byte> memory = std::vector<std::byte>(8 << 20);
  std::vector<std::byte> sectors = std::vector<std::byte>(8 * 512);
  std::vector<std::uint32_t> letters = std::vector<std::uint32_t>(exfat::upcase_room);
  std::vector<std::byte> buffer = std::vector<std::byte>(65536);
  std::vector<std::uint64_t> bitmap = std::vector<std::uint64_t>(1024);
  card_type card{{.volatile_cache = false}, memory, {}, {}};
  exfat::file file;

  vtr::lease bytes(std::uint32_t count) {
    vtr::lease all = vtr::lease::borrow(buffer);
    all.commit(count);
    return all;
  }
};

// An operation takes its own frame from the counting frames.
using operation = vtr::task<bool> (*)(std::allocator_arg_t, counting_frames&, bench&, volume_type&);

vtr::task<void> run(bench& on, volume_type& volume, operation work, counting_frames& frames,
                    bool& worked) {
  worked = co_await work(std::allocator_arg, frames, on, volume);
}

// Returns the bytes of the operation's own frame.
std::size_t run_to_end(bench& on, volume_type& volume, operation work) {
  counting_frames frames;
  bool worked = false;
  vtr::start_detached(run(on, volume, work, frames, worked));
  while (on.card.poll()) {
  }
  if (!worked)
    std::puts("this failed:");
  return frames.largest;
}

void measure(const char* what, bench& on, volume_type& volume, operation work) {
  take_free_blocks();
  const auto before = on.card.stats();
  const std::size_t own = run_to_end(on, volume, work);
  const auto after = on.card.stats();
  // An optimizing Clang puts the frames of a call into that of its caller. The pool passes on
  // a request for more than its largest block, so such a frame is not in its lists.
  const std::size_t outside = own > buckets::max_bytes ? own : 0;
  std::printf("%-24s %6zu %7zu %6zu %7zu\n", what, take_free_blocks() + outside,
              static_cast<std::size_t>(after.reads - before.reads),
              static_cast<std::size_t>(after.writes - before.writes),
              static_cast<std::size_t>(after.flushes - before.flushes));
}

vtr::task<bool> mount(std::allocator_arg_t, counting_frames&, bench& on, volume_type& volume) {
  co_return (co_await volume.mount(on.card, on.sectors, on.letters)).has_value();
}
vtr::task<bool> unmount(std::allocator_arg_t, counting_frames&, bench&, volume_type& volume) {
  co_return (co_await volume.unmount()).has_value();
}

// The same on a volume that was just mounted and knows nothing of the card yet.
void measure_fresh(const char* what, bench& on, operation work) {
  volume_type volume;
  run_to_end(on, volume, mount);
  measure(what, on, volume, work);
  run_to_end(on, volume, unmount);
}

vtr::task<bool> nothing(std::allocator_arg_t, counting_frames&, bench&, volume_type&) {
  co_return true;
}

vtr::task<bool> format(std::allocator_arg_t, counting_frames&, bench& on, volume_type&) {
  co_return (co_await exfat::format(on.card, on.sectors)).has_value();
}

vtr::task<bool> make_directory(std::allocator_arg_t, counting_frames&, bench&,
                               volume_type& volume) {
  co_return (co_await volume.mkdir("/2026")).has_value();
}

vtr::task<bool> open_new_file(std::allocator_arg_t, counting_frames&, bench& on,
                              volume_type& volume) {
  const auto opened = co_await volume.open("/2026/a long name.csv", {.create = true});
  on.file = opened.value_or(exfat::file{});
  co_return opened.has_value();
}

vtr::task<bool> add_a_record(std::allocator_arg_t, counting_frames&, bench& on,
                             volume_type& volume) {
  const auto written = (co_await volume.write(on.file, on.file.size, on.bytes(20))).first;
  const auto synced = co_await volume.sync();
  const bool both = written && synced;
  co_return both;
}

vtr::task<bool> write_much(std::allocator_arg_t, counting_frames&, bench& on, volume_type& volume) {
  const auto written = (co_await volume.write(on.file, 0, on.bytes(65536))).first;
  const auto synced = co_await volume.sync();
  const bool both = written && synced;
  co_return both;
}

vtr::task<bool> read_much(std::allocator_arg_t, counting_frames&, bench& on, volume_type& volume) {
  co_return (co_await volume.read(on.file, 0, on.bytes(0))).first.has_value();
}

vtr::task<bool> next_name(std::allocator_arg_t, counting_frames&, bench&, volume_type& volume) {
  exfat::dir_cursor place = volume.list(volume.root());
  co_return (co_await volume.next(place)).has_value();
}

vtr::task<bool> rename_file(std::allocator_arg_t, counting_frames&, bench&, volume_type& volume) {
  co_return (co_await volume.rename("/2026/a long name.csv", "/2026/another.csv")).has_value();
}

vtr::task<bool> remove_file(std::allocator_arg_t, counting_frames&, bench&, volume_type& volume) {
  co_return (co_await volume.remove("/2026/another.csv")).has_value();
}

vtr::task<bool> repair(std::allocator_arg_t, counting_frames&, bench& on, volume_type& volume) {
  co_return (co_await exfat::repair(volume, on.bitmap)).has_value();
}

// Damages the entry of the one file as a power cut would: its checksum no longer fits.
void tear_the_file(bench& on) {
  constexpr std::size_t entry = 32;
  constexpr std::byte directory{0x10};
  for (std::size_t at = 0; at + 2 * entry <= on.memory.size(); at += entry)
    if (on.memory[at] == std::byte{0x85} && on.memory[at + entry] == std::byte{0xc0} &&
        (on.memory[at + 4] & directory) == std::byte{})
      on.memory[at + 2] ^= std::byte{0xff};
}

} // namespace

int main() {
  bench test;
  volume_type first;
  std::puts("                         bytes of     requests");
  std::puts("                         frames   reads writes flushes");
  measure("nothing", test, first, nothing);
  measure("format a card of 8 MiB", test, first, format);
  measure("mount", test, first, mount);
  measure("unmount", test, first, unmount);
  measure_fresh("make a directory", test, make_directory);
  measure_fresh("open a new file in it", test, open_new_file);
  measure_fresh("the first record, sync", test, add_a_record);
  measure_fresh("one more, sync", test, add_a_record);
  measure_fresh("write 64 KiB, sync", test, write_much);
  measure_fresh("read 64 KiB", test, read_much);
  measure_fresh("the next name in a list", test, next_name);
  measure_fresh("rename the file", test, rename_file);
  measure_fresh("repair, nothing torn", test, repair);
  tear_the_file(test);
  measure_fresh("repair, the file torn", test, repair);
  measure_fresh("remove the file", test, remove_file);
  std::printf("the volume: %zu bytes, %zu for its sectors, %zu for its letters\n",
              sizeof(volume_type), test.sectors.size(),
              test.letters.size() * sizeof test.letters[0]);
}
