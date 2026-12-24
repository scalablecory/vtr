// One card after the other gives trouble, and the program says what it is.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace fat = vtr::fat;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = fat::volume<card_type>;

// guide: words
const char* in_words(fat::error code) {
  switch (code) {
  case fat::error::io:
    return "the card does not answer: it is out, or worn out";
  case fat::error::no_space:
    return "the card is full, or its first directory is";
  case fat::error::read_only:
    return "the card is write-protected, or was opened for reading only";
  case fat::error::not_fat:
    return "the card has no FAT file system, or a broken one";
  case fat::error::needs_repair:
    return "the card was pulled out too early, and needs a repair";
  case fat::error::corrupt:
    return "what is on the card makes no sense";
  case fat::error::not_found:
    return "there is no such file, or no such directory";
  case fat::error::invalid_name:
    return "a file cannot have that name";
  default:
    return "that cannot be done";
  }
}
// guide: end

// guide: save
vtr::task<fat::result<void>> save(volume_type& volume, const char* path, std::string text) {
  auto file = co_await volume.open(path, {.create = true, .truncate = true});
  if (!file)
    co_return std::unexpected(file.error());
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
  bytes.commit(static_cast<std::uint32_t>(text.size()));
  const auto written = (co_await volume.write(*file, 0, std::move(bytes))).first;
  if (!written)
    co_return std::unexpected(written.error());
  co_return co_await volume.sync();
}
// guide: end

void say(const char* what, const fat::result<void>& outcome) {
  std::printf("%-26s %s\n", what, outcome ? "saved" : in_words(outcome.error()));
}

// A fresh card for each trouble.
struct bench {
  std::vector<std::byte> memory = std::vector<std::byte>(1 << 20);
  std::vector<std::byte> sectors = std::vector<std::byte>(8 * 512);
  card_type card{{.volatile_cache = false}, memory, {}, {}};
  volume_type volume;
};

vtr::task<fat::result<void>> ready(bench& test) {
  if (const auto made = co_await fat::format(test.card, test.sectors); !made)
    co_return std::unexpected(made.error());
  co_return co_await test.volume.mount(test.card, test.sectors);
}

vtr::task<void> names(bench& test) {
  say("a new card:", co_await ready(test));
  say("a note:", co_await save(test.volume, "/note.txt", "hello"));
  say("a name with a ?:", co_await save(test.volume, "/why?.txt", "hello"));
  say("in a missing directory:", co_await save(test.volume, "/2026/note.txt", "hello"));
}

vtr::task<void> only_to_read(bench& test) {
  (void)co_await ready(test);
  (void)co_await test.volume.unmount();
  (void)co_await test.volume.mount(test.card, test.sectors, {.read_only = true});
  say("mounted to read:", co_await save(test.volume, "/note.txt", "hello"));
}

vtr::task<void> not_formatted(bench& test) {
  say("never formatted:", co_await test.volume.mount(test.card, test.sectors));
}

vtr::task<void> full(bench& test) {
  (void)co_await ready(test);
  (void)co_await save(test.volume, "/big.bin", std::string(1'000'000, 'x'));
  say("a full card:", co_await save(test.volume, "/more.bin", std::string(100'000, 'x')));
  (void)co_await test.volume.remove("/big.bin");
  say("after removing a file:", co_await save(test.volume, "/more.bin", std::string(100'000, 'x')));
}

vtr::task<void> many_names(bench& test) {
  (void)co_await ready(test);
  fat::result<void> outcome;
  int files = 0;
  for (; outcome && files < 10'000; ++files) {
    const std::string name = "/reading number " + std::to_string(files) + ".txt";
    outcome = co_await save(test.volume, name.c_str(), "");
  }
  std::printf("%d small files, then\n", files - 1);
  say("  one more:", outcome);
  (void)co_await test.volume.remove("/reading number 0.txt");
  (void)co_await test.volume.mkdir("/more");
  say("  in a directory:", co_await save(test.volume, "/more/reading.txt", ""));
}

vtr::task<void> pulled_out(bench& test) {
  (void)co_await ready(test);
  (void)co_await save(test.volume, "/note.txt", "hello");
  test.card.power_cut({});
  say("pulled out:", co_await save(test.volume, "/note.txt", "hello again"));
  test.card.power_on();
  volume_type again; // the old one still belongs to the card that went
  (void)co_await again.mount(test.card, test.sectors);
  say("put in again:", co_await save(again, "/note.txt", "hello again"));
}

vtr::task<void> bad_sectors(bench& test) {
  (void)co_await ready(test);
  test.card.fail_writes(500, 100); // a hundred blocks from block 500 on
  say("bad sectors:", co_await save(test.volume, "/big.bin", std::string(600'000, 'x')));
  say("a small file, elsewhere:", co_await save(test.volume, "/small.txt", "hello"));
}

int main() {
  for (auto trouble :
       {names, only_to_read, not_formatted, full, many_names, pulled_out, bad_sectors}) {
    bench test;
    vtr::start_detached(trouble(test));
    while (test.card.poll()) {
    }
  }
}
