// throw-trace: the line table's reader, on the table tools/image-builder/trace_names.py writes
// (`--fixture-lines`, built by CMake beside this test, so that the writer and the reader are
// checked against each other). The rows are trace_names.py's `lines_fixture()`: change both.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/lines.hpp>

namespace trace = vtr::throw_trace;

namespace {

constexpr std::uint32_t calls = 100, inlined_calls = 41;

std::vector<std::byte> fixture() {
  std::vector<std::byte> bytes;
  std::FILE* f = std::fopen(VTR_TRACE_LINES_FIXTURE, "rb");
  REQUIRE(f != nullptr);
  int c = 0;
  while ((c = std::fgetc(f)) != EOF)
    bytes.push_back(static_cast<std::byte>(c));
  std::fclose(f);
  return bytes;
}

// The table in a heap copy of exactly its size, so that ASan sees a read past its end.
struct opened {
  std::unique_ptr<std::byte[]> bytes;
  std::optional<trace::line_table> table;
  explicit opened(const std::vector<std::byte>& from) : bytes(new std::byte[from.size()]) {
    std::copy(from.begin(), from.end(), bytes.get());
    table = trace::line_table::open({bytes.get(), from.size()});
  }
};

std::string function(const trace::line_table& table, std::uint32_t number) {
  char out[300];
  return std::string(table.function(number, out));
}
std::string file(const trace::line_table& table, std::uint32_t number) {
  char out[300];
  return std::string(table.file(number, out));
}

void store32(std::vector<std::byte>& bytes, std::size_t at, std::uint32_t value) {
  for (std::size_t i = 0; i < 4; ++i)
    bytes[at + i] = static_cast<std::byte>(value >> (8 * i));
}
std::uint32_t load32(const std::vector<std::byte>& bytes, std::size_t at) {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < 4; ++i)
    value |= static_cast<std::uint32_t>(bytes[at + i]) << (8 * i);
  return value;
}

// Reads every byte of `text`, which lies in the table: ASan sees one that does not.
std::size_t touched(std::string_view text) {
  volatile std::size_t sum = 0;
  for (const char c : text)
    sum = sum + static_cast<unsigned char>(c);
  return sum;
}

// Every question the printer and the error page ask, each answer followed; the count of the
// printer's.
std::size_t walk_all(const trace::line_table& table) {
  std::size_t answers = 0;
  char out[64];
  for (std::uint32_t at = 0; at <= 0x10 * (calls + 1); ++at) {
    std::uint32_t level = 0;
    while (!table.inlined_at(at, level, out).empty())
      ++level; // each is an inlined call of the table, so it ends
    for (std::uint32_t past = 0; past <= level + 1; ++past) {
      (void)table.place_at(at, past, out);
      (void)touched(table.source_at(at, past));
    }
    auto p = table.call_returning_to(at);
    while (p) {
      ++answers;
      (void)table.file(p->file, out);
      const auto outer = table.inlined(p->inlined);
      if (!outer)
        break;
      (void)table.function(outer->function, out);
      p = outer->at;
    }
  }
  return answers;
}

} // namespace

TEST_CASE("throw-trace lines: every call has its file, its line and the function inlined there") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  CHECK_EQ(t.table->calls(), calls);
  for (std::uint32_t i = 0; i < calls; ++i) {
    const auto p = t.table->call_returning_to(0x10 * (i + 1));
    REQUIRE(p.has_value());
    CHECK_EQ(p->line, 100 + i * 7 % 50);
    CHECK_EQ(p->inlined, i % 4 == 0 ? 0u : 1 + i % inlined_calls);
    CHECK_EQ(file(*t.table, p->file), i % 3 == 0 ? "a.cpp" : i % 3 == 1 ? "ab.hpp" : "b.cpp");
  }
}

TEST_CASE("throw-trace lines: an inlined call says where it stands, outward to the function") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  for (std::uint32_t n = 1; n <= inlined_calls; ++n) {
    const auto call = t.table->inlined(n);
    REQUIRE(call.has_value());
    CHECK_EQ(call->at.inlined, n % 5 == 0 ? n - 1 : 0u);
    CHECK_EQ(call->at.line, 1000 + n);
    CHECK_EQ(call->at.file, n % 3);
    CHECK_EQ(call->function, n % 21);
    CHECK_EQ(call->application, n % 3 != 0);
  }
  CHECK_EQ(function(*t.table, 0), "ns::f00(...)");
  CHECK_EQ(function(*t.table, 19), "ns::f19(...)");
  CHECK_EQ(function(*t.table, 20), std::string(255, 'n'));
}

TEST_CASE("throw-trace lines: an address that no call returns to has no line") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  for (const std::uint32_t at : {0u, 0xfu, 0x11u, 0x1ffu, 0x201u, 0x10 * calls + 1, 0xffffffffu})
    CHECK(!t.table->call_returning_to(at).has_value());
  CHECK(!t.table->inlined(0).has_value());
  CHECK(!t.table->inlined(inlined_calls + 1).has_value());
  CHECK_EQ(function(*t.table, 400), "");
  CHECK_EQ(file(*t.table, 0xffffffff), "");
}

TEST_CASE("throw-trace lines: a call has a name and a place in each of the application's functions "
          "inlined there, innermost first, then a place in the function that holds it") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  char out[32];
  struct level {
    std::string name, place;
  };
  const auto levels = [&](std::uint32_t offset) {
    std::vector<level> found;
    for (std::uint32_t i = 0; i < 4; ++i) {
      std::string name(t.table->inlined_at(offset, i, out));
      std::string place(t.table->place_at(offset, i, out));
      if (name.empty() && place.empty())
        break;
      found.push_back({std::move(name), std::move(place)});
    }
    return found;
  };
  const auto check = [&](std::uint32_t offset, std::vector<level> expected) {
    const std::vector<level> found = levels(offset);
    REQUIRE(found.size() == expected.size());
    for (std::size_t i = 0; i < found.size(); ++i) {
      CHECK_EQ(found[i].name, expected[i].name);
      CHECK_EQ(found[i].place, expected[i].place);
    }
  };
  check(0x10, {{"", "a.cpp:100"}}); // nothing inlined
  check(0x50, {{"", "ab.hpp:128"}});
  // In inlined call 2, the application's.
  check(0x20, {{"ns::f02(...)", "ab.hpp:107"}, {"", "b.cpp:1002"}});
  // In 5, which stands in 4, both the application's.
  check(0x570,
        {{"ns::f05(...)", "b.cpp:102"}, {"ns::f04(...)", "b.cpp:1005"}, {"", "ab.hpp:1004"}});
  // In 3, the platform's: passed over.
  check(0x30, {{"", "a.cpp:1003"}});
  // In 10, the application's, which stands in 9, the platform's.
  check(0x5c0, {{"ns::f10(...)", "ab.hpp:137"}, {"", "a.cpp:1009"}});
  check(0x11, {}); // no call's
  CHECK_EQ(t.table->place_at(0x10, 0xffffffff, out), "");
  CHECK_EQ(t.table->inlined_at(0x20, 0xffffffff, out), "");
}

TEST_CASE("throw-trace lines: a place is written whole or not at all") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  char out[32];
  // A line cut short would be another line.
  CHECK_EQ(t.table->place_at(0x10, 0, {out, 9}), "a.cpp:100");
  for (std::size_t room = 0; room < 9; ++room)
    CHECK_EQ(t.table->place_at(0x10, 0, {out, room}), "");
}

TEST_CASE("throw-trace lines: a line's text is that of its file and number, where the table has "
          "it") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  CHECK_EQ(t.table->source_at(0x10, 0), "throw oops{};");
  CHECK_EQ(t.table->source_at(0x10, 1), "");
  CHECK_EQ(t.table->source_at(0x50, 0), "take(db, 9);"); // the last of them
  CHECK_EQ(t.table->source_at(0x20, 0), "");
  CHECK_EQ(t.table->source_at(0x20, 1), "");
  CHECK_EQ(t.table->source_at(0x11, 0), "");
}

TEST_CASE("throw-trace lines: a name is cut to its buffer") {
  const opened t(fixture());
  REQUIRE(t.table.has_value());
  char out[6] = {0, 0, 0, 0, 0, '#'};
  CHECK_EQ(t.table->function(19, {out, 5}), std::string_view("ns::f"));
  CHECK_EQ(t.table->function(20, {out, 5}), std::string_view("nnnnn"));
  CHECK_EQ(out[5], '#');
}

TEST_CASE("throw-trace lines: bytes that are not a whole table are refused") {
  const std::vector<std::byte> good = fixture();
  std::vector<std::byte> longer = good;
  longer.push_back(std::byte{1});
  const opened t(longer);
  REQUIRE(t.table.has_value()); // what follows a table is not part of it
  CHECK_EQ(t.table->size_bytes(), good.size());
  constexpr std::size_t header = trace::line_table::header_bytes;
  for (const std::size_t size : {std::size_t{0}, header - 1, good.size() - 1})
    CHECK(!opened({good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size)}).table);
  std::vector<std::byte> bad = good;
  bad[3] = std::byte{'2'}; // another version
  CHECK(!opened(bad).table.has_value());
  for (std::size_t part = 0; part < 5; ++part) { // the parts no longer add up to the whole
    bad = good;
    store32(bad, 16 + 4 * part, load32(good, 16 + 4 * part) + 1);
    CHECK(!opened(bad).table.has_value());
  }
  bad = good;
  store32(bad, 16, load32(good, 16) - 0x80000000u); // nor by wrapping
  store32(bad, 20, load32(good, 20) + 0x80000000u);
  CHECK(!opened(bad).table.has_value());
}

TEST_CASE("throw-trace lines: open_at takes the table's size from its header") {
  std::vector<std::byte> good = fixture();
  const auto t = trace::line_table::open_at(good.data());
  REQUIRE(t.has_value());
  CHECK_EQ(t->size_bytes(), good.size());
  good[0] = std::byte{0};
  CHECK(!trace::line_table::open_at(good.data()).has_value());
}

TEST_CASE("throw-trace lines: a damaged table is never read past its end, nor for ever") {
  const std::vector<std::byte> good = fixture();
  const std::size_t whole = walk_all(*opened(good).table);
  CHECK(whole > calls);
  // Each byte behind the header, as the largest number that goes on, and as the smallest.
  for (std::size_t at = trace::line_table::header_bytes; at < good.size(); ++at)
    for (const std::byte value : {std::byte{0xff}, std::byte{0}}) {
      std::vector<std::byte> bad = good;
      bad[at] = value;
      const opened t(bad);
      REQUIRE(t.table.has_value());
      CHECK(walk_all(*t.table) <= std::size_t{calls} * (inlined_calls + 1) * 0x11);
    }
  // Counts that the parts do not hold.
  std::vector<std::byte> bad = good;
  store32(bad, 8, 0xffffffff);
  store32(bad, 12, 0xffffffff);
  const opened t(bad);
  REQUIRE(t.table.has_value());
  (void)walk_all(*t.table);
  CHECK(!t.table->inlined(0xffffffff).has_value());
}

TEST_CASE("throw-trace lines: an inlined call that stands in itself or a later one is refused") {
  // Its first block of inlined calls starts with the row of call 1: outer call, file, line.
  std::vector<std::byte> bad = fixture();
  const std::size_t part = trace::line_table::header_bytes + load32(bad, 16);
  const std::size_t row = part + load32(bad, part);
  REQUIRE(bad[row] == std::byte{0});
  bad[row] = std::byte{1};
  CHECK(!opened(bad).table->inlined(1).has_value());
  bad[row] = std::byte{40};
  CHECK(!opened(bad).table->inlined(1).has_value());
}
