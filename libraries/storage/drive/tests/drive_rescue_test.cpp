// drive: what a person gets back from a card that has lost sectors. The card has had a life: files
// in pieces, removed ones, directories that take more than a cluster. Then it loses one to three
// sectors, the ones that say where the files are more often than others, and sometimes the power
// goes while it is written to. The person asks for each file, first in the plain way, then with
// open_from_copies(), and then has the card mended.
//
// The rule: a file is given with its own bytes, or the drive says that it cannot read it. It never
// gives other bytes, never says that there is no such file, and no list that says it is whole lacks
// a name. The search also counts how many files come back.
#include "erase_kit.hpp"
#include "kit.hpp"
#include "worn_kit.hpp"

#include <cstdio>
#include <functional>
#include <map>
#include <vtr/sim/search.hpp>

using namespace drive_tests;

namespace {

// Which sector is lost.
enum class lost : unsigned {
  first_block,
  table,       // any sector of the FAT
  first_table, // its first one, which has the root's chain
  both_tables, // FAT: the same sector of both; exFAT has one: as `first_table`
  free_map,    // exFAT's bitmap; on FAT: as `table`
  root,        // a sector of the root directory
  directory,   // of another one
  anywhere,
  count
};
constexpr const char* names_of_lost[] = {
    "the first block", "a sector of the FAT",       "the FAT's first sector", "one of both FATs",
    "the free map",    "one of the root directory", "one of a directory",     "one anywhere"};

unsigned below(sim::trial& trial, std::size_t n) {
  return static_cast<unsigned>(trial.dice().below(n));
}

// A card before anything happened to it, and where on it is what.
struct used_card {
  std::vector<std::byte> bytes;
  std::map<std::string, std::string> files;               // by path
  std::map<std::string, std::vector<std::string>> inside; // the names in each directory
  std::vector<std::size_t> table, root, directories, free_map;
  std::size_t between_tables = 0; // from a sector of the first FAT to the same one of the second
};

#if defined(DRIVE_TESTS_EXFAT)
using file_system_layout = exfat::layout;
file_system_layout layout_of(std::span<const std::byte> bytes) {
  return *exfat::parse_boot_sector(bytes, 512, bytes.size() / 512);
}
#else
using file_system_layout = fat::layout;
file_system_layout layout_of(std::span<const std::byte> bytes) {
  return *fat::parse_boot_sector(bytes, 512, bytes.size() / 512);
}
#endif

void find_places(used_card& card_was) {
  const file_system_layout on = layout_of(card_was.bytes);
  card one(card_was.bytes);
  bare_volume v(one);
  REQUIRE(v.mount(true));
  const auto add = [&](std::vector<std::size_t>& to, std::uint32_t cluster) {
    for (std::uint32_t i = 0; i < on.sectors_per_cluster; ++i)
      to.push_back(static_cast<std::size_t>(on.cluster_sector(cluster)) + i);
  };
#if defined(DRIVE_TESTS_EXFAT)
  for (std::size_t i = 0; i < (std::size_t{on.cluster_count} + 2 + 127) / 128; ++i)
    card_was.table.push_back(on.fat_offset + i);
  for (std::size_t i = 0; i < (std::size_t{on.cluster_count} + 4095) / 4096; ++i)
    card_was.free_map.push_back(on.heap_offset + i); // format() puts it first
  const auto chain = [&](const exfat::file& of, std::vector<std::size_t>& to) {
    std::uint32_t c = of.first_cluster;
    for (std::uint32_t i = 0; i < of.clusters; ++i) {
      add(to, c);
      c = of.contiguous ? c + 1 : load_le32(&card_was.bytes[on.fat_offset * 512ull + 4ull * c]);
    }
  };
#else
  for (std::size_t i = 0; i < on.fat_sectors; ++i)
    card_was.table.push_back(on.reserved + i);
  card_was.between_tables = on.fat_sectors;
  const auto chain = [&](const fat::file& of, std::vector<std::size_t>& to) {
    if (of.root && on.type != fat::fat_type::fat32) {
      for (std::uint32_t i = 0; i < on.root_sectors; ++i)
        to.push_back(static_cast<std::size_t>(on.root_start) + i);
      return;
    }
    for (std::uint32_t c = of.first_cluster; on.valid_cluster(c);) {
      add(to, c);
      c = **run(v.dev, v.vol.fat_get(c)).value;
    }
  };
#endif
  chain(v.vol.root(), card_was.root);
  for (const auto& [path, names] : card_was.inside)
    if (path != "/")
      chain(**run(v.dev, v.vol.open_existing(path)).value, card_was.directories);
}

// Every card is another one, and the same in each run.
used_card a_used_card(unsigned number) {
  used_card made_now;
  sim::trial dice_of(number + 1);
  auto& dice = dice_of.dice();
  const bool is_large = number % 3 == 0;
  card one(is_large ? blocks : 6000);
  slot in;
  in.put(one);
  test_drive on(in);
  kit::system::format_options as{.sectors_per_cluster = number % 2 == 0 ? 1u : 2u};
#if !defined(DRIVE_TESTS_EXFAT)
  if (is_large)
    as = {.type = fat::format_options::type_choice::fat32, .sectors_per_cluster = 1};
#endif
  REQUIRE(run(in, on.erase_and_format(as)).ok());
  REQUIRE(run(in, on.open()).ok());
  const std::string directories[] = {"/", "/pictures of the garden/", "/logs/", "/logs/2026/"};
  for (const std::string& path : std::span(directories).subspan(1))
    REQUIRE(run(in, on.make_directory(path)).ok());
  std::vector<std::string> paths;
  for (unsigned i = 0; i < 70; ++i) {
    const std::string& where = directories[i < 30 ? 0 : i < 55 ? 1 : 2 + i % 2];
    const std::string name = i % 3 == 0 ? "FILE" + std::to_string(i) + ".TXT"
                                        : "a picture of day " + std::to_string(i) + ".jpg";
    paths.push_back(where + name);
  }
  // In turns, so that most files are in pieces.
  for (unsigned i = 0; i < 260; ++i) {
    const std::string& path = paths[dice.below(paths.size())];
    if (dice.below(8) == 0) {
      REQUIRE(run(in, on.remove(path)).ok());
      made_now.files.erase(path);
      continue;
    }
    std::string text = path + ", " + std::to_string(i) + "\n";
    for (std::uint64_t left = dice.below(5) == 0 ? dice.below(120) : dice.below(20); left > 0;
         --left)
      text += path + " " + std::to_string(text.size()) + "\n";
    REQUIRE(run(in, on.append(path, text)).ok());
    made_now.files[path] += text;
  }
  REQUIRE(run(in, on.append(ours, "1\n")).ok());
  made_now.files[std::string(ours)] = "1\n";
  REQUIRE(run(in, on.close()).ok());
  made_now.bytes = one.bytes();
  made_now.inside = {{"/", {"pictures of the garden", "logs"}},
                     {"/pictures of the garden", {}},
                     {"/logs", {"2026"}},
                     {"/logs/2026", {}}};
  for (const auto& [path, text] : made_now.files) {
    const std::size_t slash = path.rfind('/');
    made_now.inside[slash == 0 ? "/" : path.substr(0, slash)].push_back(path.substr(slash + 1));
  }
  find_places(made_now);
  return made_now;
}

struct totals {
  unsigned cards = 0, files = 0, plainly = 0, by_copies = 0, said_lost = 0;
  unsigned whole_cards = 0, cards_with_nothing = 0, mended = 0, mended_by_copies = 0;
  unsigned lists = 0, whole_lists = 0;
  unsigned of[static_cast<unsigned>(lost::count)][3] = {}; // met; with files; all files
  std::map<std::string, unsigned> causes{};                // of the cards that give nothing
};

struct rescue {
  sim::trial& trial;
  const used_card& was;
  totals& all;
  worn now;
  std::string cut_path{}, adding{}; // what a cut broke off
  std::vector<char> memory = std::vector<char>(200'000);

  rescue(sim::trial& with, const used_card& from, totals& seen)
      : trial(with), was(from), all(seen), now(from.bytes) {}

  std::size_t choose(lost what) {
    const auto one_of = [&](const std::vector<std::size_t>& from) {
      return from.empty() ? was.table[below(trial, was.table.size())]
                          : from[below(trial, from.size())];
    };
    switch (what) {
    case lost::first_block:
      return 0;
    case lost::first_table:
    case lost::both_tables:
      return was.table[0];
    case lost::free_map:
      return one_of(was.free_map);
    case lost::root:
      return one_of(was.root);
    case lost::directory:
      return one_of(was.directories);
    case lost::anywhere:
      return below(trial, now.health.size());
    default:
      return one_of(was.table);
    }
  }

  void cut() {
    slot in;
    in.put(now.one);
    test_drive on(in, {.ours = ours});
    auto about = was.files.begin();
    std::advance(about, below(trial, was.files.size()));
    cut_path = about->first;
    adding = std::string(below(trial, 3000) + 1, 'x');
    now.one.dev.cut_power_after_writes(
        1 + below(trial, 14), {.seed = trial.dice().next(), .torn_blocks = below(trial, 4) != 0});
    trial.note("a cut in append {}: {}", cut_path, run(in, on.append(cut_path, adding)).text);
    now.one.dev.cut_power_after_writes(0, {});
    if (!now.one.dev.powered())
      now.one.dev.power_on();
  }

  // Whether the file came. Anything else that is no failure breaks the rule.
  bool ask(test_drive& on, slot& in, const std::string& path, const std::string& text,
           std::string_view when) {
    const auto got = run(in, on.load(path, std::span(memory)));
    if (!got.ok())
      return false;
    trial.must(got.value->has_value(), "{}: the drive does not say that there is no {}", when,
               path);
    const std::string_view found = **got.value;
    const bool right = found == text || (path == cut_path && (text + adding).starts_with(found) &&
                                         found.size() >= text.size());
    trial.must(right, "{}: {} has its own bytes: {} of {}", when, path, found.size(), text.size());
    return true;
  }

  // What a card that gives no file has lost of what every file needs, and what the drive says.
  std::string cause_of(const std::string& open_text) const {
    const file_system_layout on = layout_of(was.bytes);
    std::string text;
#if !defined(DRIVE_TESTS_EXFAT)
    text = on.type == fat::fat_type::fat32 ? "FAT32" : "FAT12 or FAT16";
    text += now.is_lost(0) ? ", the first block" : "";
    text += now.is_lost(6) && on.type == fat::fat_type::fat32 ? ", the backup" : "";
    text += now.is_lost(on.reserved) ? ", the first FAT's first" : "";
    text += now.is_lost(on.reserved + on.fat_sectors) ? ", the second FAT's first" : "";
    text += now.is_lost(was.root[0]) ? ", the root's first" : "";
#else
    text = "exFAT";
    text += now.is_lost(0) ? ", the first block" : "";
    text += now.is_lost(on.fat_offset) ? ", the FAT's first" : "";
    text += now.is_lost(was.root[0]) ? ", the root's first" : "";
#endif
    return text + ": " + open_text;
  }

  void look_at_lists(test_drive& on, slot& in, std::string_view when) {
    for (const auto& [path, names] : was.inside) {
      const auto got = run(in, on.list(path));
      if (!got.ok())
        continue;
      ++all.lists;
      if (!got.value->is_whole())
        continue;
      ++all.whole_lists;
      for (const std::string& name : names)
        trial.must(std::ranges::contains(*got.value, name, &drive::entry::name),
                   "{}: the list of {} that says it is whole has {}", when, path, name);
    }
  }

  void live() {
    if (below(trial, 3) == 0)
      cut();
    std::vector<unsigned> met;
    for (unsigned times = 1 + below(trial, 3) * below(trial, 2); times > 0; --times) {
      const auto what = static_cast<lost>(below(trial, static_cast<unsigned>(lost::count)));
      const std::size_t lba = choose(what);
      now.lose(lba);
      if (what == lost::both_tables)
        now.lose(lba + was.between_tables);
      met.push_back(static_cast<unsigned>(what));
      trial.note("{} is lost: {}", names_of_lost[met.back()], lba);
    }
    std::map<std::string, bool> has;
    unsigned plainly = 0, by_copies = 0;
    std::string open_text;
    {
      slot in;
      in.put(now.one);
      test_drive on(in, {.ours = ours});
      for (const auto& [path, text] : was.files)
        plainly += has[path] = ask(on, in, path, text, "at first");
      look_at_lists(on, in, "at first");
      trial.must(in.changes() == 0, "reading writes nothing");
      const auto opened = run(in, on.open_from_copies());
      open_text = opened.ok() ? "it opens, and no file can be read" : opened.text;
      trial.note("open_from_copies: {}", opened.ok() ? "open" : opened.text);
      for (const auto& [path, text] : was.files)
        if (opened.ok() && ask(on, in, path, text, "from copies") && !has[path])
          by_copies += has[path] = true;
      if (opened.ok())
        look_at_lists(on, in, "from copies");
      trial.must(in.changes() == 0, "and by copies too");
    }
    const unsigned back = plainly + by_copies;
    trial.note("{} files plainly, {} by copies, of {}", plainly, by_copies, was.files.size());
    ++all.cards;
    all.files += static_cast<unsigned>(was.files.size());
    all.plainly += plainly;
    all.by_copies += by_copies;
    all.said_lost += static_cast<unsigned>(was.files.size()) - back;
    all.whole_cards += back == was.files.size();
    all.cards_with_nothing += back == 0;
    if (back == 0)
      ++all.causes[cause_of(open_text)];
    if (met.size() == 1) {
      ++all.of[met[0]][0];
      all.of[met[0]][1] += back != 0;
      all.of[met[0]][2] += back == was.files.size();
    }
    mend();
  }

  void mend() {
    slot in;
    in.put(now.one);
    test_drive on(in, {.ours = ours});
    auto done = run(in, on.repair());
    trial.note("repair: {}", done.ok() ? "done" : done.text);
    all.mended += done.ok();
    if (!done.ok()) {
      done = run(in, on.repair_from_copies());
      trial.note("repair_from_copies: {}", done.ok() ? "done" : done.text);
      all.mended_by_copies += done.ok();
    }
    if (!done.ok())
      return;
    unsigned back = 0;
    for (const auto& [path, text] : was.files)
      back += ask(on, in, path, text, "after the repair");
    look_at_lists(on, in, "after the repair");
    const auto more = run(in, on.append("/new.txt", "new\n"));
    trial.must(more.ok(), "a mended card takes a file: {}", more.text);
    for (const auto& [path, text] : was.files)
      back -= ask(on, in, path, text, "after another file");
    trial.must(back == 0, "and loses none by it");
    if (std::ranges::contains(now.health, block::block_health::unreadable))
      return;
    (void)run(in, on.close());
    trial.must(faults_of(now.one) == 0, "the file system's check finds nothing wrong");
  }
};

void a_damaged_card(sim::trial& trial, std::reference_wrapper<const std::vector<used_card>> cards,
                    std::reference_wrapper<totals> all) {
  rescue one(trial, cards.get()[below(trial, cards.get().size())], all);
  one.live();
}

} // namespace

TEST_CASE("a card that lost sectors gives back its files or says which it cannot") {
  std::vector<used_card> cards;
  for (unsigned number = 0; number < 6; ++number)
    cards.push_back(a_used_card(number));
  totals all;
  CHECK(sim::search(60, a_damaged_card, std::cref(cards), std::ref(all)));
  std::printf("%u cards with %u files: %u read as always, %u more by copies, %u said to be lost\n",
              all.cards, all.files, all.plainly, all.by_copies, all.said_lost);
  std::printf("%u cards give all their files, %u none; %u mended, %u more from copies\n",
              all.whole_cards, all.cards_with_nothing, all.mended, all.mended_by_copies);
  std::printf("%u lists, %u of them whole\n", all.lists, all.whole_lists);
  for (unsigned i = 0; i < static_cast<unsigned>(lost::count); ++i)
    std::printf("  %s: %u cards, %u give files, %u all\n", names_of_lost[i], all.of[i][0],
                all.of[i][1], all.of[i][2]);
  for (const auto& [text, cards_of] : all.causes)
    std::printf("  no file, %u cards: %s\n", cards_of, text.c_str());
  CHECK(all.by_copies != 0);
  CHECK(all.said_lost != 0);
  CHECK(all.whole_lists != 0);
}
