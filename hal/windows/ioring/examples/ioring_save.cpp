// Saves a game so that a power cut leaves the new state or the one before, and never half of
// each. The file has two pages that take turns, and each state carries a number and a sum.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace iocp = vtr::iocp;
namespace ioring = vtr::ioring;

namespace {

constexpr std::uint32_t page_size = 4096;

// What is in the file, at the start of a page.
struct saved {
  std::uint64_t number = 0; // the highest is the newest; `save` sets it
  char place[48] = {};
  std::uint64_t sum = 0; // of all before it: says whether the page is whole

  std::uint64_t right_sum() const {
    std::uint64_t all = number + 1; // so that an empty page is never whole
    for (const char c : place)
      all = all * 31 + static_cast<unsigned char>(c);
    return all;
  }
};

// guide: save
// One save or load at a time.
struct save_file {
  ioring::block_file file;
  vtr::paged_buffer_pool<> buffers{page_size};
  std::optional<std::uint64_t> newest_number{}; // in the file, once `load` has looked

  // True once the state is on the disk. The state before it stays in the other page.
  vtr::task<bool> save(saved state) {
    if (!newest_number) // or a program that starts again would count from 1 again
      (void)co_await load();
    state.number = *newest_number + 1;
    state.sum = state.right_sum();
    vtr::lease page = buffers.try_acquire();
    if (!page)
      co_return false;
    const auto bytes = page.append(page_size);
    std::memset(bytes.data(), 0, bytes.size());
    std::memcpy(bytes.data(), &state, sizeof state);
    const auto done = co_await file.write_blocks(state.number % 2, std::move(page), {},
                                                 vtr::io::block_write::fua);
    if (!done.status)
      co_return false; // the next save goes to the same page
    newest_number = state.number;
    co_return true;
  }

  // The newest state that is whole. A page that the disk cannot read counts as not whole.
  vtr::task<std::optional<saved>> load() {
    std::optional<saved> newest;
    for (std::uint64_t at = 0; at < 2; ++at) {
      try {
        const auto got = co_await file.read_blocks(at, 1, buffers.try_acquire());
        if (!got.status)
          continue;
        saved state;
        std::memcpy(&state, got.buffer.bytes().data(), sizeof state);
        const bool whole = state.sum == state.right_sum();
        if (whole && (!newest || state.number > newest->number))
          newest = state;
      } catch (const vtr::failure& e) {
        std::printf("page %d: %s\n", static_cast<int>(at), e.what());
      }
    }
    newest_number = newest ? newest->number : 0;
    co_return newest;
  }
};
// guide: end

saved state_of(std::string_view place) {
  saved state;
  std::memcpy(state.place, place.data(), place.size());
  return state;
}

vtr::task<void> play(save_file& game) {
  try {
    const bool first = co_await game.save(state_of("the bridge"));
    const bool second = co_await game.save(state_of("the dragon's cave"));
    std::printf("saved: %s, %s\n", first ? "yes" : "no", second ? "yes" : "no");
    if (const auto now = co_await game.load())
      std::printf("we are at %s\n", now->place);

    // The next save, number 3, breaks off in the middle: its page is not whole.
    vtr::lease half = game.buffers.try_acquire();
    std::memset(half.append(page_size).data(), 'x', page_size);
    (void)co_await game.file.write_blocks(3 % 2, std::move(half));
    if (const auto now = co_await game.load())
      std::printf("after half a save, we are at %s\n", now->place);
  } catch (const vtr::failure& e) { // the disk is full, or fails
    std::printf("%s\n", e.what());
  }
}

// The same program, started again: its first save must follow those that are in the file.
vtr::task<void> play_again(save_file& game) {
  try {
    (void)co_await game.save(state_of("the castle"));
    if (const auto now = co_await game.load())
      std::printf("the next day, we are at %s\n", now->place);
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
}

void run(const std::filesystem::path& path, vtr::task<void> (*part)(save_file&)) {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  ioring::ring ring(port);
  const std::u8string name = path.u8string();
  save_file game{ioring::block_file::open(ring, reinterpret_cast<const char*>(name.c_str()),
                                          {.block_size = page_size})};
  vtr::exec::run(loop, part(game), port);
}

} // namespace

int main() {
  const auto path = std::filesystem::temp_directory_path() / "vtr_ioring_save.tmp";
  const std::vector<char> empty(2 * page_size);
  std::ofstream(path, std::ios::binary).write(empty.data(), 2 * page_size);
  try {
    run(path, play);
    run(path, play_again);
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
  std::filesystem::remove(path);
}
