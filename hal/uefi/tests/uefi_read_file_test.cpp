// read_file.hpp against a scripted firmware (fake_medium.hpp), in both of its forms.
#include "fake_medium.hpp"

#include <array>
#include <memory>
#include <string>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uefi/read_file.hpp>

namespace {

using uefi_error = vtr::uefi::file_error;
using vtr::uefi::read_file;

// What a call gave: the file's text, or the error's.
std::string shown(const std::expected<vtr::uefi::file_contents, uefi_error>& got) {
  return got ? std::string(got->text()) : std::string(describe(got.error()));
}
std::string said(uefi_error error) { return describe(error); }

// Both forms of the call, which give the same, and leave nothing open and no memory taken but the
// file's.
std::string both(fake::medium& from, std::u16string_view path) {
  const std::string first = shown(read_file(from.table, from.image(), path));
  CHECK(from.pool.size() <= 1);
  from.pool.clear();
  static std::array<std::byte, 4096> room;
  const std::string second = shown(read_file(from.table, from.image(), path, room));
  CHECK_EQ(first, second);
  CHECK_EQ(from.pool.size(), std::size_t{0});
  CHECK_EQ(from.opened, from.closed);
  return first;
}

} // namespace

TEST_CASE("read_file: a whole file, by its path") {
  fake::medium medium;
  medium.add(u"greeting.txt", "Good morning");
  medium.add_directory(u"config");
  medium.add_directory(u"config/net");
  medium.add(u"config/net/name.txt", "stick");
  medium.add(u"empty", "");
  CHECK_EQ(both(medium, u"greeting.txt"), "Good morning");
  CHECK_EQ(both(medium, u"GREETING.TXT"), "Good morning");
  CHECK_EQ(both(medium, u"config/net/name.txt"), "stick");
  CHECK_EQ(both(medium, u"\\config\\net\\name.txt"), "stick");
  CHECK_EQ(both(medium, u"//config/./net//name.txt"), "stick");
  CHECK_EQ(both(medium, u"empty"), "");
}

TEST_CASE("read_file: the memory is the firmware's loader data, and stays") {
  fake::medium medium;
  medium.add(u"a", "abc");
  const auto got = read_file(medium.table, medium.image(), u"a");
  REQUIRE(got.has_value());
  CHECK_EQ(medium.pool.count(got->bytes.data()), std::size_t{1});
  CHECK_EQ(medium.pool_type, std::uint32_t{vtr::uefi::loader_data});
}

TEST_CASE("read_file: what is not a file has its own error") {
  fake::medium medium;
  medium.add(u"a.txt", "a");
  medium.add(u"b.txt", "b");
  medium.add_directory(u"config");
  CHECK_EQ(both(medium, u"c.txt"), said(uefi_error::no_file));
  CHECK_EQ(both(medium, u"config/a.txt"), said(uefi_error::no_file));
  CHECK_EQ(both(medium, u"a.txt/b.txt"), said(uefi_error::no_file)); // not the one beside it
  CHECK_EQ(both(medium, u"config"), said(uefi_error::directory));
  CHECK_EQ(both(medium, u"config/"), said(uefi_error::directory));
  CHECK_EQ(both(medium, u""), said(uefi_error::directory));
  CHECK_EQ(both(medium, u"/"), said(uefi_error::directory));
}

TEST_CASE("read_file: the longest name of a FAT directory, and one letter more") {
  fake::medium medium;
  const std::u16string longest(255, u'n');
  medium.add(longest, "long");
  medium.add(longest + u'n', "longer");
  CHECK_EQ(both(medium, longest), "long");
  CHECK_EQ(both(medium, longest + u'n'), said(uefi_error::no_file));
}

TEST_CASE("read_file: a program that did not come from a medium with files") {
  bool fake::medium::* const faults[] = {&fake::medium::image_unknown, &fake::medium::no_files};
  for (const auto fault : faults) {
    fake::medium medium;
    medium.add(u"a", "a");
    medium.*fault = true;
    CHECK_EQ(both(medium, u"a"), said(uefi_error::no_medium));
  }
  fake::medium medium;
  medium.add(u"a", "a");
  medium.loaded.device = nullptr;
  CHECK_EQ(both(medium, u"a"), said(uefi_error::no_medium));
}

TEST_CASE("read_file: a medium that fails at each step") {
  fake::status fake::medium::* const steps[] = {&fake::medium::volume, &fake::medium::open,
                                                &fake::medium::info};
  for (const auto step : steps) {
    fake::medium medium;
    medium.add(u"a", "a");
    medium.*step = fake::device_error;
    CHECK_EQ(both(medium, u"a"), said(uefi_error::unreadable));
    medium.*step = fake::no_memory;
    CHECK_EQ(both(medium, u"a"), said(uefi_error::no_memory));
  }
  fake::medium cut;
  cut.add(u"a", "a");
  cut.info_bytes = 79; // less than a record
  CHECK_EQ(both(cut, u"a"), said(uefi_error::unreadable));
  for (const int reads : {0, 1, 2, 3}) {
    fake::medium medium;
    medium.add(u"a", "abc");
    medium.read_most = 1; // three reads, and one that finds the end
    medium.reads_before_failure = reads;
    CHECK_EQ(shown(read_file(medium.table, medium.image(), u"a")), said(uefi_error::unreadable));
    CHECK_EQ(medium.pool.size(), std::size_t{0});
  }
}

TEST_CASE("read_file: the size that the medium tells is checked against what comes") {
  fake::medium medium;
  medium.add(u"a", "abcdef");
  medium.files[u"a"].told = 5;
  CHECK_EQ(both(medium, u"a"), said(uefi_error::wrong_size));
  medium.files[u"a"].told = 7;
  CHECK_EQ(both(medium, u"a"), said(uefi_error::wrong_size));
  medium.files[u"a"].told = 0;
  CHECK_EQ(both(medium, u"a"), said(uefi_error::wrong_size));
  medium.files[u"a"].told = 6;
  CHECK_EQ(both(medium, u"a"), "abcdef");
  medium.boast = 1; // a read that says that it gave more than was asked for
  CHECK_EQ(both(medium, u"a"), said(uefi_error::unreadable));
  CHECK_EQ(medium.largest_read, std::uint64_t{7}); // of the call before: never more than fits
}

TEST_CASE("read_file: no memory is an error of its own, a size beyond all memory included") {
  fake::medium medium;
  medium.add(u"a", "abc");
  medium.pool_empty = true;
  CHECK_EQ(shown(read_file(medium.table, medium.image(), u"a")), said(uefi_error::no_memory));
  medium.pool_empty = false;
  medium.files[u"a"].told = ~std::uint64_t{0};
  CHECK_EQ(shown(read_file(medium.table, medium.image(), u"a")), said(uefi_error::no_memory));
  CHECK_EQ(medium.opened, medium.closed);
}

TEST_CASE("read_file: an array that is too short is refused, and not written past") {
  fake::medium medium;
  medium.add(u"a", "abcdef");
  const std::unique_ptr<std::byte[]> room(new std::byte[6]);
  CHECK_EQ(shown(read_file(medium.table, medium.image(), u"a", {room.get(), 5})),
           said(uefi_error::too_large));
  CHECK_EQ(medium.largest_read, std::uint64_t{0});
  CHECK_EQ(shown(read_file(medium.table, medium.image(), u"a", {room.get(), 6})), "abcdef");
}

TEST_CASE("read_file: each error has its text") {
  CHECK_EQ(vtr::testing::error_text_fault(uefi_error::no_medium, uefi_error::unreadable), "");
}

TEST_CASE("read_file: a large file is read a mebibyte at a time, and a short read goes on") {
  fake::medium medium;
  std::string large(3 * (1 << 20) + 5, ' ');
  for (std::size_t i = 0; i < large.size(); ++i)
    large[i] = static_cast<char>('a' + i * 7 % 26);
  medium.add(u"large", large);
  CHECK(shown(read_file(medium.table, medium.image(), u"large")) == large);
  CHECK_EQ(medium.largest_read, std::uint64_t{1} << 20);
  medium.read_most = 100'000;
  CHECK(shown(read_file(medium.table, medium.image(), u"large")) == large);
}
