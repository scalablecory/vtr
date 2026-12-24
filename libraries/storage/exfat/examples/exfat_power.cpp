// A recorder that runs for hours, and what a power cut leaves of its recording: each record that
// was synced, and nothing that is not the recording's own. Then a test cuts the power at each
// write.
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/partition/crc32.hpp>

namespace exfat = vtr::exfat;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = exfat::volume<card_type>;

// guide: records
// A recording is a head and then records. Each record has its length and a checksum, which also
// covers the checksum before it: a record of another recording, or one from further along in
// this one, does not fit.
struct head {
  std::uint32_t number = 0; // of the file's name
  std::uint32_t id = 0;     // drawn for each recording, for when a number comes again
};
struct record_head {
  std::uint32_t size = 0, checksum = 0;
};
constexpr std::uint32_t longest = 4096; // a damaged record may claim any size

struct recording {
  exfat::file file;
  std::uint32_t last = 0; // the checksum of the last record, or of the head
};

std::uint32_t checksum(std::uint32_t before, std::span<const std::byte> bytes) {
  const auto start = std::as_bytes(std::span(&before, 1));
  return vtr::partition::crc32_final(vtr::partition::crc32_update(
      vtr::partition::crc32_update(vtr::partition::crc32_init, start), bytes));
}
// guide: end

vtr::task<void> add(volume_type& volume, exfat::file& file, std::span<std::byte> piece) {
  vtr::lease bytes = vtr::lease::borrow(piece);
  bytes.commit(static_cast<std::uint32_t>(piece.size()));
  (co_await volume.write(file, file.size, std::move(bytes))).first.value();
}

// guide: read
// Fills `out` from a file, or throws.
vtr::task<void> read_at(volume_type& volume, exfat::file& file, std::uint64_t at,
                        std::span<std::byte> out) {
  const auto got = (co_await volume.read(file, at, vtr::lease::borrow(out))).first;
  if (got.value() != out.size())
    throw std::runtime_error("the file is shorter than that");
}
// guide: end

// guide: append
vtr::task<void> append(volume_type& volume, recording& to, std::string_view data) {
  if (data.empty() || data.size() > longest)
    throw std::length_error("a record has 1 to 4096 bytes");
  const auto content = std::as_bytes(std::span(data));
  const record_head front{static_cast<std::uint32_t>(data.size()), checksum(to.last, content)};
  std::vector<std::byte> bytes(sizeof front + content.size());
  std::memcpy(bytes.data(), &front, sizeof front);
  std::ranges::copy(content, bytes.begin() + sizeof front);
  co_await add(volume, to.file, bytes);
  to.last = front.checksum;
}

// The record at `at`, or an empty text when no whole one is there. Throws when the card cannot
// be read: that is not the end of the recording.
vtr::task<std::string> record_at(volume_type& volume, recording& from, std::uint64_t at) {
  record_head front;
  if (from.file.size - at < sizeof front)
    co_return "";
  co_await read_at(volume, from.file, at, std::as_writable_bytes(std::span(&front, 1)));
  if (front.size == 0 || front.size > longest || from.file.size - at - sizeof front < front.size)
    co_return "";
  std::string data(front.size, ' ');
  co_await read_at(volume, from.file, at + sizeof front, std::as_writable_bytes(std::span(data)));
  if (front.checksum != checksum(from.last, std::as_bytes(std::span(data))))
    co_return "";
  from.last = front.checksum;
  co_return data;
}
// guide: end

// guide: whole
// Calls `use` with each whole record of a recording. Returns where the last one ends, or 0 for a
// file that is no recording of that number.
template <class Use>
vtr::task<std::uint64_t> play(volume_type& volume, recording& what, std::uint32_t number,
                              Use& use) {
  head top;
  if (what.file.size < sizeof top)
    co_return 0;
  co_await read_at(volume, what.file, 0, std::as_writable_bytes(std::span(&top, 1)));
  if (top.number != number)
    co_return 0;
  what.last = checksum(0, std::as_bytes(std::span(&top, 1)));
  std::uint64_t end = sizeof top;
  for (;;) {
    const std::string data = co_await record_at(volume, what, end);
    if (data.empty())
      co_return end;
    use(data);
    end += sizeof(record_head) + data.size();
  }
}

std::string path_of(std::uint32_t number) {
  return "/Recordings/" + std::to_string(number) + ".rec";
}

// Cuts a recording at the end of its last whole record. Returns how many bytes went.
vtr::task<std::uint64_t> cut_to_records(volume_type& volume, std::uint32_t number) {
  recording what{(co_await volume.open(path_of(number))).value()};
  auto ignore = [](const std::string&) {};
  const std::uint64_t size = what.file.size;
  const std::uint64_t end = co_await play(volume, what, number, ignore);
  if (end == 0 || end == size) // nothing in it yet, or somebody else's file, or in order
    co_return 0;
  (co_await volume.truncate(what.file, end)).value(); // safe when it returns
  co_return size - end;
}
// guide: end

// guide: newest
// The recorder's files are called 1.rec, 2.rec and so on. Returns the highest number, 0 for none.
vtr::task<std::uint32_t> newest(volume_type& volume) {
  std::uint32_t highest = 0;
  const exfat::file directory = (co_await volume.open("/Recordings", {.write = false})).value();
  exfat::dir_cursor place = volume.list(directory);
  for (;;) {
    const auto entry = co_await volume.next(place);
    if (!entry && entry.error() == exfat::error::not_found)
      co_return highest; // that was the last one
    const std::string name(entry.value().name_view());
    std::uint32_t number = 0;
    std::from_chars(name.data(), name.data() + name.size(), number);
    if (!entry->is_dir() && number < 1'000'000'000 && name == std::to_string(number) + ".rec")
      highest = std::max(highest, number);
  }
}
// guide: end

// guide: start
struct after_a_cut {
  int brought_back = 0;    // files whose entry was half written
  std::uint64_t taken = 0; // bytes at the end of the recording that were not whole records
};

// Mounts the card, and puts it in order if the power went while it was in use.
vtr::task<after_a_cut> start(volume_type& volume, card_type& card, std::span<std::byte> sectors,
                             std::span<std::uint32_t> letters) {
  after_a_cut found;
  (co_await volume.mount(card, sectors, letters)).value();
  if (volume.needs_repair()) {
    std::vector<std::uint64_t> bitmap(exfat::repair_bitmap_words(volume.geometry()));
    std::array<exfat::repair_note, 8> notes;
    exfat::repair_report report;
    (co_await exfat::repair(volume, bitmap, &report, notes)).value();
    const std::size_t noted = std::min<std::size_t>(report.notes, notes.size());
    for (const exfat::repair_note& note : std::span(notes).first(noted))
      found.brought_back += note.removed ? 0 : 1; // note.name_view() says which: tell your user
  }
  const auto made = co_await volume.mkdir("/Recordings");
  if (!made && made.error() != exfat::error::exists)
    made.value(); // throws
  const std::uint32_t last = co_await newest(volume);
  if (last != 0) // every time: the repair may have happened before, or on another machine
    found.taken = co_await cut_to_records(volume, last);
  co_return found;
}
// guide: end

// The `i`-th thing that a source has to say, of many lengths.
std::string next_from(const std::string& source, int i) {
  return source + " " + std::to_string(i) +
         std::string(static_cast<std::size_t>(i * 97 % 700), '.');
}

// guide: record
vtr::task<void> record(volume_type& volume, std::string source, int records, int& safe) {
  const std::uint32_t number = co_await newest(volume) + 1;
  recording to{
      (co_await volume.open(path_of(number), {.create = true, .exclusive = true})).value()};
  head top{number, std::random_device{}()};
  const auto bytes = std::as_writable_bytes(std::span(&top, 1));
  co_await add(volume, to.file, bytes);
  to.last = checksum(0, bytes);
  for (int i = 1; i <= records; ++i) {
    co_await append(volume, to, next_from(source, i));
    (co_await volume.sync()).value();
    safe = i; // from here on this one is safe
  }
}
// guide: end

constexpr int records_a_start = 12;

struct memory_of_a_volume {
  std::vector<std::byte> sectors = std::vector<std::byte>(8 * 512);
  std::vector<std::uint32_t> letters = std::vector<std::uint32_t>(exfat::upcase_room);
};

// `found` is for the first start after a cut that gets the card in order.
vtr::task<void> recorder(card_type& card, std::optional<after_a_cut>& found, int& safe) {
  memory_of_a_volume memory;
  volume_type volume;
  const after_a_cut now = co_await start(volume, card, memory.sectors, memory.letters);
  if (!found)
    found = now;
  co_await record(volume, "new", records_a_start, safe);
  (co_await volume.unmount()).value();
}

// A card on which a recording was deleted: its records are still in the free clusters.
vtr::task<void> used_card(card_type& card) {
  memory_of_a_volume memory;
  (co_await exfat::format(card, memory.sectors)).value();
  volume_type volume;
  co_await start(volume, card, memory.sectors, memory.letters);
  int safe = 0;
  co_await record(volume, "old", 10 * records_a_start, safe);
  (co_await volume.remove(path_of(1))).value();
  (co_await volume.unmount()).value();
}

// Counts the records of recording 1, and those among them that are not its own.
vtr::task<void> look(card_type& card, int& records, int& foreign) {
  memory_of_a_volume memory;
  volume_type volume;
  (co_await volume.mount(card, memory.sectors, memory.letters, {.read_only = true})).value();
  auto file = co_await volume.open(path_of(1), {.write = false});
  if (!file && file.error() == exfat::error::not_found)
    co_return;
  recording what{file.value()};
  auto compare = [&](const std::string& data) { foreign += data != next_from("new", ++records); };
  const std::uint64_t end = co_await play(volume, what, 1, compare);
  foreign += end != what.file.size;
}

// guide: card
// A card in memory that keeps writes in a cache until it is told to flush.
struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536); // the unflushed writes
  card_type card{{}, memory, cache, log};
};
// guide: end

vtr::task<void> note_success(vtr::task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::bad_expected_access<exfat::error>&) { // as when the power goes
  }
}

bool run(card_type& card, vtr::task<void> work) {
  bool worked = false;
  vtr::start_detached(note_success(std::move(work), worked));
  while (card.poll()) {
  }
  return worked;
}

int main() {
  test_card before(std::vector<std::byte>(1 << 20));
  if (!run(before.card, used_card(before.card)))
    return 1;

  int cuts = 0, brought_back = 0, with_an_end = 0, missing = 0, not_its_own = 0;
  for (unsigned write = 1;; ++write)
    for (unsigned seed = 0; seed < 100; ++seed) {
      test_card test(before.memory);
      std::optional<after_a_cut> found;
      int safe = 0, ignored = 0;
      // A bad card: it leaves each write that it had not flushed half done.
      test.card.cut_power_after_writes(write,
                                       {.seed = seed * 1000 + write, .keep = false, .lose = false});
      run(test.card, recorder(test.card, found, safe));
      if (test.card.powered()) { // the recorder was done before that
        std::printf("%d power cuts\n", cuts);
        std::printf("%d times the recording's entry was half written, and brought back\n",
                    brought_back);
        std::printf("%d of those times it had other bytes after its last record\n", with_an_end);
        std::printf("after the next start, a synced record was missing %d times,\n", missing);
        std::printf("and the recording had something not its own %d times\n", not_its_own);
        return 0;
      }
      // The next start loses its power too, at one of its first writes.
      found.reset();
      test.card.power_on();
      test.card.cut_power_after_writes(1 + seed % 20, {.seed = seed * 1000 + write + 1});
      run(test.card, recorder(test.card, found, ignored));
      test.card.power_on();
      if (!run(test.card, recorder(test.card, found, ignored)) || !found) {
        std::puts("the recorder did not start again");
        return 1;
      }
      brought_back += found->brought_back != 0;
      with_an_end += found->taken != 0;
      int records = 0, foreign = 0;
      if (!run(test.card, look(test.card, records, foreign)))
        return 1;
      ++cuts;
      missing += records < safe;
      not_its_own += foreign != 0;
    }
}
