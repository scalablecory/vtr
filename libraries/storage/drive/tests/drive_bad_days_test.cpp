// drive: the bad days of a card, drawn at random. The power goes, once or again while the card is
// being mended; the sector that was being written is whole, mixed, or cannot be read any more,
// alone or with its seven neighbours; a sector goes bad by itself; requests fail and work again;
// somebody pulls the card out or puts another one in, a copy of it among them; the card had another
// owner before. What must be on it afterwards comes from what the program was told, not from what
// the drive did: what a call said is safe is there, or the drive says that it cannot read it. It
// never gives other bytes, nor says that there is no such file, and nobody else's file is touched.
#include "erase_kit.hpp"
#include "kit.hpp"
#include "worn_kit.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <vtr/sim/search.hpp>

using namespace drive_tests;

namespace {

using drive_error = drive::error;

// How the sector is that the power cut hit.
enum class torn : unsigned { whole, mixed, unreadable, unreadable_with_neighbours, count };
enum class trouble : unsigned { none, cut, bad_sector, failures, pulled, count };

// What a search met, all its runs together.
struct seen_troubles {
  unsigned of[static_cast<unsigned>(trouble::count)][static_cast<unsigned>(torn::count)] = {};
  unsigned second_cuts = 0, full = 0, unreadable_files = 0, broken_calls = 0, days = 0;
  unsigned lost_cards = 0, by_copies = 0, half_written = 0;
  unsigned went_on = 0,
           cuts_after = 0; // the station did after a call that failed, and then the cut
};

unsigned below(sim::trial& trial, std::size_t n) {
  return static_cast<unsigned>(trial.dice().below(n));
}

struct station_file {
  std::string_view path;
  std::optional<std::string> safe{}; // what the last call that returned said is there
  // What it may also be since a call that did not return: each is a whole contents.
  std::vector<std::optional<std::string>> perhaps{};
  // The bytes that a broken append was adding: any beginning of them may be there.
  std::string adding{};

  // `mixed`: the cut left half a sector written, and that can cost the end of a file that was
  // being written to (README, "Known hazards").
  [[nodiscard]] bool may_be(const std::optional<std::string>& now, bool mixed) const {
    if (now == safe || std::ranges::contains(perhaps, now))
      return true;
    if (adding.empty() || !now)
      return false;
    const std::string had = safe.value_or(""), all = had + adding;
    return (mixed || now->size() >= had.size()) && all.starts_with(*now);
  }
  [[nodiscard]] bool is_known() const { return perhaps.empty() && adding.empty(); }
  void is(std::optional<std::string> now) {
    safe = std::move(now);
    perhaps.clear();
    adding.clear();
  }
};

std::string size_of(const std::optional<std::string>& text) {
  return text ? std::to_string(text->size()) + " bytes" : "no file";
}

// A garden station that writes to its card for some days.
struct station {
  using station_drive = kit::drive<counting_slot>; // one that keeps what a failed flush lost
  sim::trial& trial;
  seen_troubles& all;
  card one;
  std::vector<block::block_health> health;
  // What this kind of card does with a sector that a cut hits: its reads fail, or it is mixed.
  const bool fails_torn;
  counting_slot in;
  station_file files[5] = {{ours},
                           {"/settings"},
                           {"/pictures of the garden/first tomato.jpg"},
                           {"/pictures of the garden/a rather long name.jpg"},
                           {"/NOTES.TXT"}};
  unsigned day = 0, lines = 0;
  bool hurt = false;      // some sector could not be read at some time
  bool stays_bad = false; // one never will be again
  bool mixed = false;     // one was left half written today
  bool over = false;      // the station's person buys another card
  std::vector<char> memory = std::vector<char>(400'000);

  static constexpr drive::options how{.ours = ours};

  station(sim::trial& with, seen_troubles& seen, bool is_large)
      : trial(with), all(seen), one(is_large ? blocks : 4096, {.seed = with.dice().next()}),
        health(is_large ? blocks : 4096), fails_torn(below(trial, 4) != 0) {
    if (fails_torn)
      one.dev.torn_blocks_fail(health);
    in.put(one);
    station_drive on(in, how);
    kit::system::format_options as{};
#if !defined(DRIVE_TESTS_EXFAT)
    if (is_large)
      as = {.type = fat::format_options::type_choice::fat32, .sectors_per_cluster = 1};
#endif
    REQUIRE(run(in, on.erase_and_format(as)).ok());
    REQUIRE(run(in, on.make_directory("/pictures of the garden")).ok());
    files[0].is("");
  }

  template <class E>
  E any() {
    return static_cast<E>(below(trial, static_cast<unsigned>(E::count)));
  }

  // One call, chosen at random. What it was told is in the file that it was about.
  bool work(station_drive& on) {
    station_file& about = files[below(trial, std::size(files))];
    std::string bytes = "line " + std::to_string(++lines) + " of day " + std::to_string(day) + "\n";
    if (below(trial, 4) == 0)
      while (bytes.size() < 5000)
        bytes += "and " + std::to_string(bytes.size()) + " bytes more\n";
    // Nobody adds to a file without knowing what is in it.
    const unsigned what = about.is_known() ? below(trial, 10) : 5 + below(trial, 5);
    const char* said = "";
    std::string why;
    if (what < 5) {
      said = "append";
      const auto got = run(in, on.append(about.path, bytes));
      why = got.text;
      if (got.ok())
        about.is(about.safe.value_or("") + bytes);
      else
        about.adding = bytes;
    } else if (what < 9) {
      said = "keep";
      const auto got = run(in, on.keep(about.path, bytes));
      why = got.text;
      if (got.ok())
        about.is(bytes);
      else
        about.perhaps.emplace_back(bytes);
    } else {
      said = "remove";
      const auto got = run(in, on.remove(about.path));
      why = got.text;
      if (got.ok()) {
        // A call that broke off may have made it.
        const bool may_be_there = about.safe || !about.adding.empty() || !about.perhaps.empty();
        trial.must(*got.value ? may_be_there : about.may_be(std::nullopt, false),
                   "remove() knows whether {} is there", about.path);
        about.is(std::nullopt);
      } else {
        about.perhaps.emplace_back(std::nullopt);
      }
    }
    if (what < 9 && !why.empty() && !about.safe)
      about.perhaps.emplace_back(std::string{}); // there, and empty
    trial.note("  {} {}, {} bytes: {}", said, about.path, bytes.size(), why.empty() ? "done" : why);
    all.broken_calls += !why.empty();
    return why.empty();
  }

  torn any_torn() {
    constexpr torn of_failing[] = {torn::whole, torn::unreadable, torn::unreadable_with_neighbours};
    if (!fails_torn)
      return below(trial, 3) == 0 ? torn::whole : torn::mixed;
    return of_failing[below(trial, std::size(of_failing))];
  }
  // What the next cut does to the sector that is being written.
  block::power_faults cut_with(torn how_torn) {
    if (fails_torn)
      one.dev.torn_blocks_fail(health, how_torn == torn::unreadable_with_neighbours ? 8 : 1);
    return {.seed = trial.dice().next(), .torn_blocks = how_torn != torn::whole};
  }
  // The power comes back, if it was gone.
  bool lights(torn how_torn) {
    one.dev.cut_power_after_writes(0, {});
    if (one.dev.powered())
      return false;
    one.dev.power_on();
    mixed |= how_torn == torn::mixed;
    hurt |= how_torn >= torn::unreadable;
    std::string lost;
    for (std::size_t lba = 0; lba < health.size(); ++lba)
      if (health[lba] == block::block_health::unreadable)
        lost += " " + std::to_string(lba);
    trial.note("  the power was gone; not to be read:{}", lost.empty() ? " none" : lost);
    return true;
  }
  [[nodiscard]] bool is_hurt() const {
    return stays_bad || std::ranges::contains(health, block::block_health::unreadable);
  }

  // Every file as this drive reads it. `repaired`: each of them has to come.
  void look(station_drive& on, std::string_view when, bool repaired = false) {
    for (station_file& f : files) {
      const auto got = run(in, on.load(f.path, std::span(memory)));
      if (!got.ok()) {
        // The entries of an exFAT file can lie in two sectors, of which the cut let one be written:
        // until a repair the file that was being changed cannot be opened (exfat's README, 6).
        const bool half_written =
            kit::is_exfat && !repaired && !f.is_known() && got.is(kit::system::error::corrupt);
        all.half_written += half_written && !hurt;
        trial.must(hurt || half_written, "{}, day {}: {} can be read, and not: {}", when, day,
                   f.path, got.text);
        ++all.unreadable_files;
        continue;
      }
      std::optional<std::string> now;
      if (*got.value)
        now.emplace(**got.value);
      trial.must(f.may_be(now, mixed), "{}, day {}: {} has what was safe, {}, and not {}", when,
                 day, f.path, size_of(f.safe), size_of(now));
    }
  }

  // What a person does whose card is damaged, as the refusals tell them. Nobody else has used it.
  std::string mend(station_drive& on) {
    const auto got = run(in, on.repair());
    if (got.ok())
      return {};
    trial.must(got.text.find("repair_from_copies()") == std::string::npos ||
                   got.is(drive_error::first_block_lost),
               "day {}: repair() says what helps", day);
    if (!got.is(drive_error::first_block_lost))
      return got.text;
    ++all.by_copies;
    return run(in, on.repair_from_copies()).text;
  }

  // Calls that write no file, between one that failed and the next: whatever they are, the drive
  // still knows what the failure left in question.
  void other_calls(station_drive& on) {
    for (unsigned calls = below(trial, 4); calls > 0; --calls) {
      const unsigned what = below(trial, 5);
      switch (what) {
      case 0:
        (void)run(in, on.load(files[below(trial, std::size(files))].path, std::span(memory)));
        break;
      case 1:
        (void)run(in, on.open({.read_only = true}));
        break;
      case 2:
        (void)run(in, on.open_from_copies());
        break;
      case 3:
        (void)run(in, on.erase_partition({}));
        break;
      default:
        break;
      }
      if (what != 0)
        (void)run(in, on.close());
      trial.note("  another call: {}", what);
    }
  }

  void live() {
    ++day, ++all.days;
    mixed = false;
    const auto what = any<trouble>();
    torn sector = what == trouble::cut ? any_torn() : torn::whole;
    bool will_be_cut = what == trouble::cut;
    trial.note("day {}", day);
    {
      station_drive on(in, how);
      if (below(trial, 2) == 0) {
        const auto got = run(in, on.open());
        trial.must(got.ok() || hurt, "day {}: the drive opens, and not: {}", day, got.text);
      }
      for (unsigned calls = below(trial, 4); calls > 0; --calls)
        (void)work(on);
      switch (what) {
      case trouble::cut:
        one.dev.cut_power_after_writes(1 + below(trial, 40), cut_with(sector));
        break;
      case trouble::bad_sector: {
        // The beginning of the volume, where its tables are, more often than anywhere else.
        const unsigned where = below(trial, 4);
        const unsigned lba = where == 0   ? 0
                             : where == 1 ? below(trial, 200)
                                          : below(trial, health.size());
        // On a card of the other kind a write does not help it either.
        if (fails_torn)
          health[lba] = block::block_health::unreadable;
        else
          one.dev.fail_reads(lba, 1);
        stays_bad = stays_bad || !fails_torn;
        hurt = true;
        trial.note("  sector {} cannot be read any more", lba);
        break;
      }
      case trouble::failures:
        in.fail_at = 1 + below(trial, 60);
        in.fail_count = 1 + below(trial, 8);
        break;
      case trouble::pulled:
        in.pull_at = 1 + below(trial, 40);
        break;
      default:
        break;
      }
      for (unsigned calls = 1 + below(trial, 8); calls > 0; --calls) {
        if (work(on))
          continue;
        // What the station does after a call that failed is look, or go on with the same drive.
        if (what != trouble::failures || !one.dev.powered() || below(trial, 4) == 0)
          break;
        ++all.went_on;
        other_calls(on);
        if (!will_be_cut && below(trial, 2) == 0) {
          will_be_cut = true;
          sector = any_torn();
          one.dev.cut_power_after_writes(1 + below(trial, 12), cut_with(sector));
          trial.note("  and soon a cut");
        }
      }
      all.cuts_after += what == trouble::failures && !one.dev.powered();
      ++all.of[static_cast<unsigned>(what)][static_cast<unsigned>(sector)];
    }
    in.fail_at = in.pull_at = 0;
    one.dev.fail_next(0); // of a request that came when the power was gone already
    in.put(one);
    // The evening's drive is another one, which believes what the card shows. After a flush that
    // failed that is true only of a card that was without power (README, "After a call that threw
    // because the disk failed").
    if (!lights(sector) && what == trouble::failures) {
      one.dev.power_cut({.seed = trial.dice().next(), .torn_blocks = false}); // nothing under way
      one.dev.power_on();
      trial.note("  the card is put away");
    }
    evening();
  }

  void evening() {
    {
      station_drive on(in, how);
      const unsigned before = in.changes();
      look(on, "in the evening");
      trial.must(in.changes() == before, "day {}: reading writes nothing", day);
    }
    // The power goes again while the drive mends the card.
    for (unsigned cuts = below(trial, 3); cuts > 0; --cuts) {
      const torn sector = any_torn();
      one.dev.cut_power_after_writes(1 + below(trial, 12), cut_with(sector));
      {
        station_drive on(in, how);
        (void)mend(on);
      }
      if (!lights(sector))
        break;
      ++all.second_cuts;
      in.put(one);
      station_drive on(in, how);
      look(on, "after a second cut");
    }
    station_drive on(in, how);
    const std::string mended = mend(on);
    trial.note("  repair: {}", mended.empty() ? "done" : mended);
    trial.must(mended.empty() || hurt, "day {}: a card that can be read is mended, and not: {}",
               day, mended);
    look(on, "after the repair", mended.empty());
    if (!mended.empty()) {
      ++all.lost_cards;
      over = true;
      return;
    }
    // What is there now is what the station goes on with. What cannot be read is lost.
    for (station_file& f : files) {
      const auto got = run(in, on.load(f.path, std::span(memory)));
      if (!got.ok())
        over = true;
      else
        f.is(*got.value ? std::optional<std::string>(**got.value) : std::nullopt);
    }
    if (over)
      return;
    if (!files[0].safe) { // so that the card is known as the station's
      over = !run(in, on.append(ours, "")).ok();
      files[0].is("");
    }
    if (over || is_hurt())
      return;
    bare_volume whole(one);
    trial.must(whole.mount(true), "day {}: the volume mounts", day);
    trial.must(whole.faults() == 0, "day {}: the file system's check finds nothing wrong", day);
  }

  // Leaves room for a few kilobytes.
  void fill() {
    station_drive on(in, how);
    const auto free = run(in, on.free_bytes());
    REQUIRE(free.ok());
    const std::uint64_t left = 1024 + below(trial, 12'000);
    if (*free.value > left)
      REQUIRE(
          run(in, on.keep("/film", std::string(static_cast<std::size_t>(*free.value - left), 'f')))
              .ok());
    ++all.full;
    trial.note("the card is nearly full");
  }
};

void bad_days(sim::trial& trial, std::reference_wrapper<seen_troubles> all) {
  // A small card is FAT12; every fourth one is large, and FAT32.
  station garden(trial, all, trial.dice().below(4) == 0);
  if (trial.dice().below(4) == 0)
    garden.fill();
  for (int days = 4; days > 0 && !garden.over; --days)
    garden.live();
}

// A card that was one volume with this program's file once, and then got partitions and an owner
// who filled the one for files.
struct handed_on {
  std::size_t first;
  std::vector<std::byte> bytes;
};
std::vector<handed_on> all_handed_on() {
  std::vector<handed_on> all;
  for (const std::size_t first : {2048u, 8192u, 32768u, 65536u, 131072u}) {
    std::vector<std::byte> bytes = made();
    bytes.resize((first + blocks) * 512);
    const std::vector<std::byte> of_now = made(first, false, 2);
    std::copy(of_now.begin() + static_cast<std::ptrdiff_t>(first * 512), of_now.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(first * 512));
    const pt::mbr_entry one[] = {
        {.type = 0x0c, .first = static_cast<std::uint32_t>(first), .count = blocks}};
    std::ranges::fill(std::span(bytes).first(512), std::byte{0});
    REQUIRE(pt::build_mbr(std::span(bytes).first(512), one, 7));
    all.push_back({first, std::move(bytes)});
  }
  return all;
}

// Some sectors are lost at the beginning of the disk or of the partition, and then this program
// does what it does each day. The person who asks for the old copies says nothing about writing.
void of_somebody_else(sim::trial& trial,
                      std::reference_wrapper<const std::vector<handed_on>> cards) {
  const handed_on& was = cards.get()[trial.dice().below(cards.get().size())];
  card one(was.bytes);
  std::vector<block::block_health> health(one.dev.geometry().block_count);
  one.dev.torn_blocks_fail(health);
  bool table_is_lost = false;
  for (unsigned lost = 1 + below(trial, 3); lost > 0; --lost) {
    const std::size_t from = below(trial, 3) == 0 ? was.first : 0;
    const std::size_t lba = from + (below(trial, 2) == 0 ? 0 : below(trial, 40));
    health[lba] = block::block_health::unreadable;
    table_is_lost |= lba == 0;
    trial.note("partition at {}: sector {} is lost", was.first, lba);
  }
  slot in;
  in.put(one);
  test_drive on(in, {.ours = ours});
  std::vector<char> memory(200'000);
  for (unsigned calls = 1 + below(trial, 6); calls > 0; --calls) {
    std::string why;
    switch (below(trial, 6)) {
    case 0:
      why = "append: " + run(in, on.append(ours, "2\n")).text;
      break;
    case 1:
      why = "keep: " + run(in, on.keep(ours, "2\n")).text;
      break;
    case 2:
      why = "open: " + run(in, on.open()).text;
      break;
    case 3:
      why = "repair: " + run(in, on.repair()).text;
      break;
    case 4:
      why = "open_from_copies: " + run(in, on.open_from_copies()).text;
      break;
    default: {
      const auto got = run(in, on.load(large, std::span(memory)));
      why = "load: " + got.text;
      if (got.ok() && !on.opened_from_copies())
        trial.must(text_of(*got.value) == long_text(), "load() gives the owner's film");
    }
    }
    trial.note("  {}", why);
  }
  // A person whose reader is a good one finds the partition where it is.
  card copy(one.bytes());
  if (!table_is_lost)
    trial.must(
        std::ranges::equal(std::span(copy.media).first(512), std::span(was.bytes).first(512)),
        "the table of the partitions is as it was");
  else
    trial.must(health[0] == block::block_health::unreadable, "nobody writes a new first block");
  std::ranges::copy(std::span(was.bytes).first(512), copy.media.begin());
  bare_volume now(copy, was.first, blocks);
  trial.must(now.mount(true), "the owner's volume is there");
  const std::string film = long_text();
  const auto in_partition = std::span(copy.media).subspan((was.first) * 512);
  const auto found = std::ranges::search(in_partition, std::as_bytes(std::span(film)).first(512));
  trial.must(!found.empty(), "the owner's film is there");
  trial.must(
      std::ranges::equal(std::span(found.begin(), film.size()), std::as_bytes(std::span(film))),
      "and has its bytes");
}

// Hands that change the card at the request of a number, with or without the reader noticing.
class hands : public slot {
public:
  card* next = nullptr;
  unsigned at = 0;     // 0: not
  bool unseen = false; // that request fails, and the next ones go on with the other card
  bool counts = false; // the reader has a number that says so
  bool changed = false;
  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return finds_; }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    move();
    return slot::read_blocks(lba, count, std::move(buffer), stop);
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    move();
    return slot::write_blocks(lba, std::move(data), stop, how);
  }

private:
  void move() {
    if (at == 0 || --at != 0)
      return;
    changed = true;
    ++finds_;
    if (unseen) {
      fail_at = fail_count = 1;
      unnoticed = next;
      failed = false;
    } else {
      put(*next);
    }
  }
  std::uint32_t finds_ = 1;
};
// The same reader without that number.
class blind_hands : public hands {
  using hands::medium_finds;
};

struct exchanged {
  unsigned calls = 0, on_the_other = 0;
};

// The card that comes in is a copy of the first one with more in it, or one that somebody made anew
// on another computer. Each has this program's file. Nothing in any file goes, on either of them,
// and each line that is safe is on one.
template <class Hands>
void another_card(sim::trial& trial, std::reference_wrapper<const std::vector<std::byte>> blank,
                  std::reference_wrapper<exchanged> all) {
  card mine(blank.get());
  const auto lines_from = [](char who, unsigned from, unsigned to) {
    std::string text;
    for (; from < to; ++from)
      text += std::string(1, who) + "," + std::to_string(from) + "\n";
    return text;
  };
  const auto fill = [&](card& of, std::string_view path, const std::string& text) {
    slot in;
    in.put(of);
    test_drive on(in);
    REQUIRE(run(in, on.append(path, text)).ok());
  };
  const std::string old = lines_from('a', 0, below(trial, 400));
  fill(mine, ours, old);
  const std::string film = long_text().substr(0, 50'000);
  fill(mine, large, film);
  const bool is_copy = below(trial, 3) != 0;
  card other(is_copy ? mine.bytes() : blank.get());
  const std::string more = lines_from('b', 0, below(trial, 400));
  if (is_copy) {
    fill(other, ours, more);
  } else {
    fill(other, "/theirs.txt", film);
    fill(other, ours, more);
  }
  const std::string of_other = is_copy ? old + more : more;

  Hands in;
  in.put(mine);
  in.next = &other;
  in.at = 1 + below(trial, 60);
  in.unseen = below(trial, 2) == 0;
  trial.note("{} comes at request {}, {}", is_copy ? "a copy" : "another card", in.at,
             in.unseen ? "unseen" : "seen");
  kit::drive<Hands> on(in, {.ours = ours});
  if (below(trial, 2) == 0)
    (void)run(in, on.open());
  std::vector<std::pair<std::string, bool>> sent; // and whether it is safe
  for (unsigned number = 0; number < 8; ++number) {
    const std::string line =
        "c," + std::to_string(number) +
        (below(trial, 3) == 0 ? std::string(1500, 'x') + "\n" : std::string("\n"));
    const auto got = run(in, on.append(ours, line));
    trial.note("  append {}: {}", number, got.ok() ? "done" : got.text);
    sent.emplace_back(line, got.ok());
    ++all.get().calls;
  }
  (void)run(in, on.close());

  // Without its end, which a call that failed may have left, each file has whole lines.
  const auto rest_of = [&](card& of, const std::string& had, std::string_view which) {
    {
      slot again;
      again.put(of);
      test_drive mending(again, {.ours = ours});
      trial.must(run(again, mending.repair()).ok(), "{} is mended", which);
    }
    const std::string now = loaded(of, ours);
    trial.must(now.starts_with(had), "{} has all that was in the file", which);
    bare_volume whole(of);
    trial.must(whole.mount(true) && whole.faults() == 0, "{} has no fault", which);
    return now.substr(had.size());
  };
  const std::string here = rest_of(mine, old, "the first card");
  const std::string there = rest_of(other, of_other, "the other card");
  for (const auto& [line, is_safe] : sent)
    if (is_safe)
      trial.must(here.contains(line) || there.contains(line), "a line that is safe is on a card");
  trial.must(loaded(mine, large) == film, "the film is on the first card");
  trial.must(loaded(other, is_copy ? large : "/theirs.txt") == film, "and on the other one");
  all.get().on_the_other += there.empty() ? 0 : 1;
}

// What a cut left of the files on a disk whose flush lies.
struct after_a_lie {
  unsigned as_told = 0, older = 0, gone = 0, other_bytes = 0, not_mended = 0, not_opened = 0;
};

// The disk says yes to each flush and writes nothing back. No program can know that, so what it
// was told is safe may be lost, or have other bytes. A file that was there before and that no call
// was about is whole, or the drive says that nothing can be read: the directory's own chain broke.
void a_flush_that_lies(sim::trial& trial, std::reference_wrapper<const std::vector<std::byte>> had,
                       std::reference_wrapper<after_a_lie> all) {
  card one(had.get(), {.flush_lies = true});
  slot in;
  in.put(one);
  constexpr std::string_view paths[] = {ours, "/settings", "/a rather long name.jpg"};
  std::vector<std::optional<std::string>> each[std::size(paths)]; // what it was, one after another
  each[0].emplace_back(loaded(one, ours));
  each[1].emplace_back(std::nullopt);
  each[2].emplace_back(std::nullopt);
  {
    test_drive on(in, {.ours = ours});
    for (unsigned number = 1 + below(trial, 12); number > 0; --number) {
      const unsigned which = below(trial, std::size(paths));
      std::string bytes = "call " + std::to_string(number) + "\n";
      if (below(trial, 3) == 0)
        bytes.append(4000, 'x');
      const bool adds = below(trial, 2) == 0;
      const auto got =
          adds ? run(in, on.append(paths[which], bytes)) : run(in, on.keep(paths[which], bytes));
      trial.must(got.ok(), "a call works as on any disk: {}", got.text);
      each[which].emplace_back(adds ? each[which].back().value_or("") + bytes : bytes);
    }
  }
  one.dev.power_cut({.seed = trial.dice().next()});
  one.dev.power_on();

  in.put(one);
  test_drive on(in, {.ours = ours});
  std::vector<char> memory(200'000);
  const auto film_is_whole = [&] {
    const auto film = run(in, on.load(large, std::span(memory)));
    trial.must(film.ok() && *film.value && text_of(*film.value) == long_text(),
               "a file that no call was about is whole");
  };
  if (const auto got = run(in, on.repair()); !got.ok()) {
    ++all.get().not_mended;
    trial.must(got.is(drive_error::beyond_repair), "a repair that cannot be says so: {}", got.text);
    // Then what it says helps: to read the files, where the volume still opens, and to begin anew.
    if (const auto film = run(in, on.load(large, std::span(memory)));
        film.is(drive_error::beyond_repair))
      ++all.get().not_opened;
    else
      film_is_whole();
    const auto made_anew = run(in, on.erase_and_format());
    trial.must(made_anew.ok(), "the disk is made usable: {}", made_anew.text);
    trial.must(run(in, on.append(ours, "1\n")).ok(), "and takes files again");
    return;
  }
  for (std::size_t i = 0; i < std::size(paths); ++i) {
    const auto got = run(in, on.load(paths[i], std::span(memory)));
    trial.must(got.ok(), "a mended card can be read: {}", got.text);
    std::optional<std::string> now;
    if (*got.value)
      now.emplace(**got.value);
    if (now == each[i].back())
      ++all.get().as_told;
    else if (!now)
      ++all.get().gone;
    else if (std::ranges::contains(each[i], now))
      ++all.get().older;
    else
      ++all.get().other_bytes;
  }
  film_is_whole();
  (void)run(in, on.close());
  bare_volume whole(one);
  trial.must(whole.mount(true) && whole.faults() == 0, "the mended card has no fault");
}

} // namespace

TEST_CASE("a disk whose flush lies loses what was safe, and never another file in silence") {
  const std::vector<std::byte> had = made();
  after_a_lie all;
  CHECK(sim::search(100, a_flush_that_lies, std::cref(had), std::ref(all)));
  std::printf("files after the cut: %u as told, %u as an earlier call left them, %u gone, %u with "
              "other bytes; %u cards not mended, %u of them not opened\n",
              all.as_told, all.older, all.gone, all.other_bytes, all.not_mended, all.not_opened);
  CHECK(all.as_told != 0);
  CHECK(all.older + all.gone != 0);
  CHECK(all.other_bytes != 0); // README, "Known hazards"
  if (kit::is_exfat)
    CHECK(all.not_mended > all.not_opened);
}

TEST_CASE("on a hundred bad days nothing that was safe is lost in silence") {
  seen_troubles all;
  CHECK(sim::search(40, bad_days, std::ref(all)));
  std::printf(
      "%u days, %u calls broken off, %u times gone on after one, %u cuts then, %u second cuts, %u "
      "full cards, %u files that could not be read, %u of them half written on a sound card, %u "
      "repairs from copies, %u cards given up\n",
      all.days, all.broken_calls, all.went_on, all.cuts_after, all.second_cuts, all.full,
      all.unreadable_files, all.half_written, all.by_copies, all.lost_cards);
  CHECK(all.cuts_after != 0);
  for (const auto& kind : all.of)
    CHECK(kind[0] != 0);
  for (const unsigned times : all.of[static_cast<unsigned>(trouble::cut)])
    CHECK(times != 0);
  CHECK(all.second_cuts != 0);
  CHECK(all.full != 0);
}

TEST_CASE("a card that was this program's once keeps what its owner now has on it") {
  const auto cards = all_handed_on();
  CHECK(sim::search(40, of_somebody_else, std::cref(cards)));
}

TEST_CASE("when the card is exchanged no file on either loses anything") {
  card one;
  bare_volume v(one);
  v.format();
  exchanged with_number, without;
  CHECK(sim::search(60, another_card<hands>, std::cref(v.bytes), std::ref(with_number)));
  CHECK(sim::search(60, another_card<blind_hands>, std::cref(v.bytes), std::ref(without)));
  CHECK(with_number.on_the_other != 0);
  CHECK(without.on_the_other != 0);
}
