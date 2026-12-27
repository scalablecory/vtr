// throw-trace-linux: the name table appended to a program's file (vtr/throw_trace/appended.hpp).
// Files written here: a program part, then a table and its footer, whole and damaged; and
// this test's own executable, whose table vtr_trace_names appended after its link
// (CMakeLists.txt), read back from /proc/self/exe as web_host::hosted_symbols reads it.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/appended.hpp>

namespace runtime = vtr::throw_trace::linux_runtime;

// NOLINTNEXTLINE(readability-identifier-naming,bugprone-reserved-identifier): the linker's
extern "C" const char __ehdr_start[];

// A function of this file: the table classes it as the application's (CMakeLists.txt gives
// this file as the application's source).
[[gnu::noinline]] int appended_probe(int x) {
  asm volatile("");
  return x + 1;
}

namespace {

void put32(std::vector<std::byte>& out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i)
    out.push_back(static_cast<std::byte>(value >> (8 * i)));
}

// A table of one function, `ns::f()` at 0x100 for 0x80 bytes, the application's: the
// layout of tools/image-builder/trace_names.py (change both).
std::vector<std::byte> one_function_table() {
  const std::string_view name = "ns::f()";
  std::vector<std::byte> out;
  for (const char c : std::string_view("VTRN"))
    out.push_back(static_cast<std::byte>(c));
  out.push_back(std::byte{3}); // version 3, little-endian
  out.push_back(std::byte{0});
  out.push_back(std::byte{16}); // names per restart point
  out.push_back(std::byte{1});  // classed
  // The function rows' part: the one block's start, then its row in seven-bit groups.
  const std::byte rows[] = {std::byte{4},    std::byte{0},    std::byte{0},
                            std::byte{0},    std::byte{0x80}, std::byte{0x02}, // start 0x100
                            std::byte{0x80}, std::byte{0x01},                  // size 0x80
                            std::byte{1}}; // name 0, doubled, plus 1: the application's
  put32(out, static_cast<std::uint32_t>(28 + sizeof rows + 4 + 1 + name.size()));
  put32(out, 1);           // functions
  put32(out, 0);           // types
  put32(out, 1);           // names
  put32(out, sizeof rows); // the function rows' part
  out.insert(out.end(), std::begin(rows), std::end(rows));
  put32(out, 0); // the one restart point
  out.push_back(static_cast<std::byte>(name.size()));
  for (const char c : name)
    out.push_back(static_cast<std::byte>(c));
  return out;
}

// A file of `program` bytes of 0xcc, then `tail`; its path, removed by the destructor.
struct temporary_file {
  std::string path;
  temporary_file(std::size_t program, const std::vector<std::byte>& tail) {
    char name[] = "/tmp/vtr-appended-XXXXXX";
    const int fd = ::mkstemp(name);
    REQUIRE(fd >= 0);
    path = name;
    std::vector<std::byte> bytes(program, std::byte{0xcc});
    bytes.insert(bytes.end(), tail.begin(), tail.end());
    REQUIRE(::write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()));
    ::close(fd);
  }
  ~temporary_file() { ::unlink(path.c_str()); }
  temporary_file(const temporary_file&) = delete;
  temporary_file& operator=(const temporary_file&) = delete;
};

// `table` and its footer: the table's size (or `size` when given) and `magic`.
std::vector<std::byte> with_footer(std::vector<std::byte> table, std::uint32_t size,
                                   std::string_view magic = "VTRN") {
  put32(table, size);
  for (const char c : magic)
    table.push_back(static_cast<std::byte>(c));
  return table;
}

std::string name_at(const vtr::throw_trace::name_table& table, std::uint32_t offset) {
  char out[64];
  std::uint32_t into = 0;
  return std::string(table.function_at(offset, out, into));
}

} // namespace

TEST_CASE("throw-trace-linux appended: a table after the program part is read from the file") {
  const auto table = one_function_table();
  // A program part that is not a whole page, so the table starts inside a mapped page.
  const temporary_file file(5000, with_footer(table, static_cast<std::uint32_t>(table.size())));
  const runtime::appended_names names(file.path.c_str());
  REQUIRE(names.table().has_value());
  CHECK_EQ(names.table()->size_bytes(), table.size());
  CHECK_EQ(name_at(*names.table(), 0x110), "ns::f()");
  CHECK(names.table()->classed());
  CHECK(names.table()->application_at(0x17f));
}

TEST_CASE("throw-trace-linux appended: a file with no footer, a footer cut off or a missing "
          "file has no table") {
  const auto table = one_function_table();
  const temporary_file bare(5000, {});
  CHECK(!runtime::appended_names(bare.path.c_str()).table());
  // The table without its footer, as after a tool that cut the file's end.
  const temporary_file no_footer(5000, table);
  CHECK(!runtime::appended_names(no_footer.path.c_str()).table());
  // The footer's last bytes cut: its magic is no longer at the end.
  auto cut = with_footer(table, static_cast<std::uint32_t>(table.size()));
  cut.resize(cut.size() - 3);
  const temporary_file cut_file(5000, cut);
  CHECK(!runtime::appended_names(cut_file.path.c_str()).table());
  // Shorter than a footer.
  const temporary_file tiny(3, {});
  CHECK(!runtime::appended_names(tiny.path.c_str()).table());
  CHECK(!runtime::appended_names("/nonexistent/vtr-appended").table());
}

TEST_CASE("throw-trace-linux appended: a footer whose size runs past the file has no table, and "
          "nothing before the file is mapped") {
  const auto table = one_function_table();
  const auto past = static_cast<std::uint32_t>(5000 + table.size() + 1);
  const temporary_file file(5000, with_footer(table, past));
  CHECK(!runtime::appended_names(file.path.c_str()).table());
  const temporary_file huge(5000, with_footer(table, 0xffffffffU));
  CHECK(!runtime::appended_names(huge.path.c_str()).table());
}

TEST_CASE("throw-trace-linux appended: a footer whose size disagrees with the table's own has "
          "no table") {
  const auto table = one_function_table();
  // The footer claims 8 bytes more: the table its header describes ends before the footer.
  const auto longer = static_cast<std::uint32_t>(table.size() + 8);
  auto padded = table;
  padded.resize(table.size() + 8, std::byte{0});
  const temporary_file file(5000, with_footer(padded, longer));
  CHECK(!runtime::appended_names(file.path.c_str()).table());
  // A footer that is right, before a table whose header is not one.
  auto damaged = table;
  damaged[0] = std::byte{'X'};
  const temporary_file bad(5000, with_footer(damaged, static_cast<std::uint32_t>(table.size())));
  CHECK(!runtime::appended_names(bad.path.c_str()).table());
}

TEST_CASE("throw-trace-linux appended: this program's own table names and classes its functions "
          "at their offsets from the ELF header") {
  const runtime::appended_names names("/proc/self/exe");
  REQUIRE(names.table().has_value());
  const auto at = reinterpret_cast<std::uintptr_t>(&appended_probe) -
                  reinterpret_cast<std::uintptr_t>(__ehdr_start);
  REQUIRE(at <= 0xffffffffU);
  const auto offset = static_cast<std::uint32_t>(at);
  CHECK_EQ(name_at(*names.table(), offset), "appended_probe(...)");
  CHECK(names.table()->application_at(offset));
  CHECK(appended_probe(1) == 2);
}
