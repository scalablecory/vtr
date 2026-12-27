// The C++ that the studio writes. snippets.txt has the snippet of each design of recipes.hpp,
// after a line "@ FAULTS LINK" with the number of reasons for which the page says that it does
// not compile. Three tests share that file: this one, that the studio's code writes it; the one
// in a browser, that the page does (page_test.html); and the ones that compile it, that a
// compiler takes each snippet, or refuses it for as many reasons (snippet_shard.py).
#include <cstdio>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/derive.hpp>

#include "../studio/snippet.hpp"
#include "recipes.hpp"

namespace theme = vtr::theme;

namespace {
std::string file_text(const char* path) {
  std::string out;
  std::FILE* const file = std::fopen(path, "rb");
  REQUIRE(file != nullptr);
  char part[4096];
  for (std::size_t got = 1; got != 0;) {
    got = std::fread(part, 1, sizeof part, file);
    out.append(part, got);
  }
  std::fclose(file);
  return out;
}

int faults_of(const studio::design& what) {
  const theme::recipe whole = what.built();
  int out = 0;
  for (const studio::note& each : studio::find_notes(whole, theme::derive_wide(whole)))
    out += each.matters == studio::weight::fault;
  return out;
}

std::string all_snippets() {
  std::string out;
  for (const recipe_of& each : recipes) {
    auto read = studio::read_link(each.link);
    REQUIRE(read.has_value());
    studio::design& what = read->what;
    for (const char way : each.ways)
      CHECK(go(what, way));
    const std::uint32_t made = theme::fingerprint(what.look);
    out += "@ " + std::to_string(faults_of(what)) + " ";
    out += studio::write_link(what, made).view();
    out += "\n";
    out += studio::write_snippet(what, made, false).view();
  }
  return out;
}

int count(std::string_view text, std::string_view piece) {
  int out = 0;
  for (std::size_t at = text.find(piece); at != text.npos; at = text.find(piece, at + 1))
    ++out;
  return out;
}
} // namespace

TEST_CASE("the snippets are those of snippets.txt, which compilers and the page are held to") {
  const std::string now = all_snippets();
  const bool same = now == file_text(STUDIO_SNIPPETS);
  CHECK(same);
  if (same)
    return;
  std::FILE* const out = std::fopen(STUDIO_SNIPPETS_NOW, "wb");
  REQUIRE(out != nullptr);
  std::fwrite(now.data(), 1, now.size(), out);
  std::fclose(out);
  std::puts("wrote what they are now to " STUDIO_SNIPPETS_NOW);
}

TEST_CASE("the snippets that are compiled have every kind of line, and some have faults") {
  const std::string text = file_text(STUDIO_SNIPPETS);
  for (const char* line : {".partner(theme::harmony::analogous)",
                           ".partner(theme::harmony::triad)",
                           ".partner(theme::harmony::complement)",
                           ".partner(0x",
                           ".contrast(theme::level::high)",
                           ".with(theme::light, ",
                           ".with(theme::dark, ",
                           ".with(on_accent, 0x",
                           ".add(series, ",
                           ".clear_of({success, warning, danger, info})",
                           ".readable_on(surface, ",
                           ".exempt(accent, ",
                           ".exempt(series, danger)",
                           ".expect(0x",
                           "using namespace theme::roles;",
                           "from(theme::oklch(",
                           ".partner(theme::oklch(",
                           ".with(danger, theme::oklch(",
                           ".with(theme::dark, accent, theme::oklch(",
                           ".third()",
                           ".third(0x",
                           ".third(theme::oklch(",
                           ".with(theme::dark, third, 0x",
                           ".exempt(third, accent)"})
    if (!text.contains(line))
      CHECK_EQ(std::string_view(), line);
  for (int size = studio::fewest_series; size <= studio::most_series; ++size)
    CHECK(text.contains("series{\"series\", " + std::to_string(size) + "}"));
  const int whole = count(text, "@ 0 "), refused = count(text, "@ ") - whole;
  CHECK(whole >= 36);
  CHECK(refused >= 6);
}

TEST_CASE("each line of a snippet names the part that takes it back") {
  auto read = studio::read_link("seed=6d28d9&harmony=triad&third=found&contrast=high"
                                "&dark.accent=8044f2"
                                "&both.danger=c2185b&series=3&leave=accent.danger&pin=1");
  REQUIRE(read.has_value());
  const auto marked = studio::write_snippet(read->what, 1, true);
  std::string_view rest = marked.view();
  std::string bare;
  int parts = 0;
  while (!rest.empty()) {
    const std::string_view line = rest.substr(0, rest.find('\n'));
    rest.remove_prefix(line.size() + 1);
    const std::size_t tab = line.find('\t');
    REQUIRE(tab != line.npos);
    bare += line.substr(tab + 1);
    bare += '\n';
    const std::string_view part = line.substr(0, tab);
    studio::design without = read->what;
    if (!part.empty() && part != "seed") {
      ++parts;
      CHECK(studio::undo_part(without, part));
      const auto after = studio::write_snippet(without, 1, false);
      CHECK(!after.view().contains(line.substr(tab + 1)) || line.ends_with(';'));
    } else {
      CHECK(!studio::undo_part(without, part));
    }
  }
  CHECK_EQ(parts, 11); // the chart has four lines
  CHECK_EQ(std::string_view(bare), studio::write_snippet(read->what, 1, false).view());
}
