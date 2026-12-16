// throw-trace: the embedded name table's reader, on the table tools/image-builder/
// trace_names.py writes (`--fixture`, built by CMake beside this test: the writer and the
// reader are checked against each other). The fixture's rows are trace_names.py's
// `fixture()`: change both.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/names.hpp>

namespace trace = vtr::throw_trace;

namespace {

std::vector<std::byte> fixture() {
  std::vector<std::byte> bytes;
  std::FILE* f = std::fopen(VTR_TRACE_NAMES_FIXTURE, "rb");
  REQUIRE(f != nullptr);
  int c = 0;
  while ((c = std::fgetc(f)) != EOF)
    bytes.push_back(static_cast<std::byte>(c));
  std::fclose(f);
  return bytes;
}

// The name at `offset`, and the offset into its function (0xffffffff when none).
struct named {
  std::string name;
  std::uint32_t into = 0xffffffff;
};
named function_at(const trace::name_table& table, std::uint32_t offset) {
  char out[300];
  named n;
  std::uint32_t into = 0xffffffff;
  n.name = std::string(table.function_at(offset, out, into));
  n.into = into;
  return n;
}

void store32(std::vector<std::byte>& bytes, std::size_t at, std::uint32_t value) {
  for (int i = 0; i < 4; ++i)
    bytes[at + i] = static_cast<std::byte>(value >> (8 * i));
}

} // namespace

TEST_CASE("throw-trace names: every function is found by any offset inside it") {
  const auto bytes = fixture();
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  CHECK(table->functions() == 41);
  CHECK(table->types() == 2);
  CHECK(table->size_bytes() == bytes.size());
  for (std::uint32_t i = 0; i < 40; ++i) {
    char want[16];
    std::snprintf(want, sizeof want, "ns::f%02u()", static_cast<unsigned>(i));
    const std::uint32_t start = 0x100 * (i + 1);
    CHECK(function_at(*table, start).name == want);
    CHECK(function_at(*table, start).into == 0);
    const named last = function_at(*table, start + 0x7f);
    CHECK(last.name == want);
    CHECK(last.into == 0x7f);
  }
}

TEST_CASE("throw-trace names: a classed table tells the application's functions, by any "
          "offset inside them") {
  const auto bytes = fixture();
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  CHECK(table->classed());
  for (std::uint32_t i = 0; i < 40; ++i) {
    const bool mine = i == 1 || i == 38;
    const std::uint32_t start = 0x100 * (i + 1);
    CHECK_EQ(table->application_at(start), mine);
    CHECK_EQ(table->application_at(start + 0x7f), mine);
    // The class bit is not part of the name's index.
    if (mine) {
      char want[16];
      std::snprintf(want, sizeof want, "ns::f%02u()", static_cast<unsigned>(i));
      CHECK_EQ(function_at(*table, start).name, std::string(want));
    }
  }
  CHECK(!table->application_at(0x280)); // past the application's ns::f01()'s end
  CHECK(!table->application_at(0x3000));
  CHECK(!table->application_at(0));
}

TEST_CASE("throw-trace names: an unclassed table has no application's functions") {
  auto bytes = fixture();
  bytes[7] = std::byte{0}; // the header's flags: not classed
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  CHECK(!table->classed());
  CHECK(!table->application_at(0x200)); // ns::f01(), whose row still has the bit
  CHECK_EQ(function_at(*table, 0x200).name, std::string("ns::f01()"));
}

TEST_CASE("throw-trace names: an offset outside every function has no name") {
  const auto bytes = fixture();
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  CHECK(function_at(*table, 0).name.empty());      // before the first
  CHECK(function_at(*table, 0xff).name.empty());   // just before the first
  CHECK(function_at(*table, 0x180).name.empty());  // one past the first's end
  CHECK(function_at(*table, 0x2a00).name.empty()); // a gap
  CHECK(function_at(*table, 0x3010).name.empty()); // past the last
  CHECK(function_at(*table, 0xffffffff).name.empty());
  CHECK(function_at(*table, 0x180).into == 0xffffffff);
}

TEST_CASE("throw-trace names: a 255-byte name is whole, and cut to a smaller buffer") {
  const auto bytes = fixture();
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  CHECK(function_at(*table, 0x3008).name == std::string(255, 'n'));
  char small[8];
  std::uint32_t into = 0;
  CHECK(table->function_at(0x3008, small, into) == "nnnnnnnn");
  CHECK(into == 8);
  CHECK(table->function_at(0x100, std::span<char>{}, into).empty());
}

TEST_CASE("throw-trace names: a type is found by its name string's offset, exactly") {
  const auto bytes = fixture();
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  char out[64];
  CHECK(table->type_at(0x5000, out) == "vtr::state_conflict");
  CHECK(table->type_at(0x5010, out) == "oops");
  CHECK(table->type_at(0x5001, out).empty());
  CHECK(table->type_at(0x4fff, out).empty());
  CHECK(table->type_at(0x5020, out).empty());
}

TEST_CASE("throw-trace names: bytes that are not a table are refused") {
  const auto good = fixture();
  const auto refused = [](std::span<const std::byte> bytes) {
    return !trace::name_table::open(bytes).has_value();
  };
  CHECK(!refused(good));
  CHECK(refused(std::span(good).first(23)));
  auto magic = good;
  magic[3] = std::byte{'X'};
  CHECK(refused(magic));
  auto version = good;
  version[4] = std::byte{1};
  CHECK(refused(version));
  auto block = good;
  block[6] = std::byte{0};
  CHECK(refused(block));
  // The table says it is longer than the bytes given.
  CHECK(refused(std::span(good).first(good.size() - 1)));
  // Rows past its size.
  auto rows = good;
  store32(rows, 12, 0x10000000);
  CHECK(refused(rows));
  // A total under the header.
  auto total = good;
  store32(total, 8, 20);
  CHECK(refused(total));
}

TEST_CASE("throw-trace names: a restart point past the table names nothing") {
  // The first restart offset, after the header, 41 function rows and 2 type rows.
  constexpr std::size_t restarts = 24 + 41 * 12 + 2 * 8;
  auto bytes = fixture();
  store32(bytes, restarts, 0xfffffff0);
  const auto table = trace::name_table::open(bytes);
  REQUIRE(table.has_value());
  CHECK(function_at(*table, 0x100).name.empty());
  CHECK(function_at(*table, 0x3000).name.empty()); // the first block's first name
  char out[32];
  CHECK(table->type_at(0x5010, out) == "oops"); // the third block's
}

TEST_CASE("throw-trace names: open_at takes the table's size from its header") {
  auto bytes = fixture();
  const std::size_t size = bytes.size();
  bytes.resize(size + 16, std::byte{0xee});
  const auto table = trace::name_table::open_at(bytes.data());
  REQUIRE(table.has_value());
  CHECK(table->size_bytes() == size);
  char out[32];
  CHECK(table->type_at(0x5010, out) == "oops");
  bytes[0] = std::byte{'X'};
  CHECK(!trace::name_table::open_at(bytes.data()).has_value());
}

TEST_CASE("throw-trace names: bytes past the table are not part of it") {
  auto longer = fixture();
  const std::size_t size = longer.size();
  longer.resize(size + 64, std::byte{0xee});
  const auto table = trace::name_table::open(longer);
  REQUIRE(table.has_value());
  CHECK(table->size_bytes() == size);
}

namespace {

// A footer for an appended table of `size` bytes, with `magic`.
std::array<std::byte, trace::name_table::footer_bytes> footer(std::uint32_t size,
                                                              const char* magic = "VTRN") {
  std::array<std::byte, trace::name_table::footer_bytes> out{};
  for (int i = 0; i < 4; ++i) {
    out[i] = static_cast<std::byte>(size >> (8 * i));
    out[4 + i] = static_cast<std::byte>(magic[i]);
  }
  return out;
}

} // namespace

TEST_CASE("throw-trace names: an appended table starts its size before the footer") {
  // A 100-byte table at the end of a 1,000-byte file: 892 bytes of program before it.
  CHECK(trace::name_table::appended_at(footer(100), 1000) == std::optional<std::uint64_t>{892});
  // A table that is the whole file but its footer.
  CHECK(trace::name_table::appended_at(footer(100), 108) == std::optional<std::uint64_t>{0});
  // The smallest table, a header alone.
  CHECK(trace::name_table::appended_at(footer(24), 1000) == std::optional<std::uint64_t>{968});
}

TEST_CASE("throw-trace names: a footer without the magic, too short for a header or past the "
          "file's start is refused") {
  CHECK(!trace::name_table::appended_at(footer(100, "VTRX"), 1000));
  CHECK(!trace::name_table::appended_at(footer(100, "XTRN"), 1000));
  CHECK(!trace::name_table::appended_at(footer(23), 1000));
  CHECK(!trace::name_table::appended_at(footer(101), 108));
  CHECK(!trace::name_table::appended_at(footer(0xffffffff), 1000));
  // A file shorter than a footer (its last bytes are not one).
  CHECK(!trace::name_table::appended_at(footer(24), 4));
}

TEST_CASE("throw-trace names: a damaged name is cut at the table's end, never read past") {
  // The names sort as the 255 n's, ns::f00() to ns::f39(), oops, vtr::state_conflict: the
  // last is the table's last bytes. Its table is cut 5 bytes short, its length unchanged.
  auto bytes = fixture();
  bytes.resize(bytes.size() - 5);
  store32(bytes, 8, static_cast<std::uint32_t>(bytes.size()));
  const auto cut = trace::name_table::open(bytes);
  REQUIRE(cut.has_value());
  char out[64];
  CHECK(cut->type_at(0x5000, out) == "vtr::state_con");
  CHECK(cut->type_at(0x5010, out) == "oops");
}
