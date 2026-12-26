// The parts of a drive that need no file system: the names of files beside, the window on a
// device, and the codes. What a drive does is tested with each file system
// (testing/station.hpp).
#include <vtr/drive/drive.hpp>
#include <vtr/fat/name.hpp>
#include <vtr/testing/testing.hpp>

#include <string>
#include <string_view>

using namespace vtr;

TEST_CASE("a file beside is known by its name's length, its ending and eight digits") {
  const auto checksum_beside = [](std::string_view found, std::string_view wanted) {
    return drive::detail::checksum_beside(found, wanted, fat::all_letters::capital);
  };
  constexpr std::string_view name = "settings.txt";
  CHECK_EQ(checksum_beside("settings.txt.1A2B3C4D.new", name).value_or(0), 0x1a2b3c4du);
  CHECK_EQ(checksum_beside("SETTINGS.TXT.1a2b3c4d.NEW", name).value_or(0), 0x1a2b3c4du);
  for (const std::string_view other :
       {"settings.txt", "settings.txt.new", "settings.txt.1A2B3C4.new", "settings.txt.1A2B3C4G.new",
        "settings.txt_1A2B3C4D.new", "settings.txt.1A2B3C4D.old", "settingsXtxt.1A2B3C4D.new",
        "settings.txt.1A2B3C4D.new2", "settings.txt.+A2B3C4D.new"})
    CHECK(!checksum_beside(other, name));
  // By the volume's letters: a capital can have another number of bytes than its small letter.
  CHECK(checksum_beside("ÉTÉ.1A2B3C4D.new", "été").has_value());
  CHECK(checksum_beside("ⱥ.1A2B3C4D.new", "Ⱥ").has_value());
  CHECK(!checksum_beside("ÉTÉ.1A2B3C4D.new", "ete").has_value());
  CHECK(!drive::detail::checksum_beside("ÉTÉ.1A2B3C4D.new", "été", fat::ascii_letters::capital));
  CHECK(!checksum_beside("\xff.1A2B3C4D.new", "\xff").has_value()); // no name on any volume
}

TEST_CASE("a path is split at its last slash") {
  using drive::detail::split;
  CHECK(split("/a/b.txt").directory == "/a");
  CHECK(split("/a/b.txt").name == "b.txt");
  CHECK(split("/b.txt").directory.empty());
  CHECK(split("b.txt").name == "b.txt");
  CHECK(split("/a/").name.empty());
}

TEST_CASE("each code has a text, a kind and an errc") {
  for (int code = 0; code <= static_cast<int>(drive::error::unsuitable_alignment); ++code) {
    const auto why = static_cast<drive::error>(code);
    CHECK(std::string_view(describe(why)) != "unknown error");
    bool thrown = false;
    try {
      drive::detail::raise_by_code(why);
    } catch (const vtr::failure& e) {
      thrown = e.is(why) && e.code() == to_errc(why);
      CHECK_EQ(std::string(e.what()), std::string(describe(why)));
    }
    CHECK(thrown);
  }
  CHECK(std::string_view(describe(static_cast<drive::error>(200))) == "unknown error");
}
