// The steps of file_calls.hpp over a disk whose every call can fail, and what a secret's memory
// and errors promise.
#include "made_up_files.hpp"
#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/calls.hpp>
#include <vtr/secrets/error.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using secrets::error;
using secrets::known;
using secrets::outcome;
using secrets::testing::content_of;
using secrets::testing::made_up_disk;
using secrets::testing::power_cut;

namespace {

namespace steps = secrets::file_steps;

constexpr std::string_view path = "key";

struct refused {
  bool any = false;
  error why{};
  bool operator==(error other) const { return any && why == other; }
};
template <class Call>
refused refusal_of(Call call) {
  try {
    call();
  } catch (const failure& e) {
    for (const auto& each : errors_of(error{}).entries)
      if (e.is(each.code))
        return {true, each.code};
  }
  return {};
}

template <class Call>
std::string_view thrown_kind(Call call) {
  try {
    call();
  } catch (const invalid_argument&) {
    return "invalid_argument";
  }
  return "";
}

struct drawing {
  std::string_view text = "drawn";
  int times = 0;
  secrets::bytes operator()() {
    ++times;
    return secrets::bytes(std::as_bytes(std::span(text)));
  }
};

std::string read_or_make(made_up_disk& disk, drawing& draw) {
  return std::string(steps::read_or_make(disk, path, draw).content.text());
}

std::size_t position(const made_up_disk& disk, std::string_view what) {
  for (std::size_t i = disk.done.size(); i-- > 0;)
    if (disk.done[i] == what)
      return i;
  return ~std::size_t{0};
}

} // namespace

TEST_CASE("secrets: made once, and read after that") {
  made_up_disk disk;
  drawing draw;
  CHECK_EQ(read_or_make(disk, draw), "drawn");
  CHECK_EQ(disk.text(path), "drawn");
  CHECK_EQ(disk.names.size(), 1u);
  // The rights are looked at while there is no secret, and the content is on the disk before it
  // has its name.
  CHECK(position(disk, "who_can") < position(disk, "write"));
  CHECK(position(disk, "flush") < position(disk, "give_name"));
  CHECK(position(disk, "give_name") < position(disk, "flush_name"));
  draw.text = "another";
  CHECK_EQ(read_or_make(disk, draw), "drawn");
  CHECK_EQ(draw.times, 1);
}

TEST_CASE("secrets: a program learns that it made the secret just now, and only then") {
  made_up_disk disk;
  drawing draw;
  CHECK(steps::read_or_make(disk, path, draw).made);
  CHECK(!steps::read_or_make(disk, path, draw).made);
  made_up_disk second;
  second.before_name = [&] { second.put(path, "the other's"); };
  CHECK(!steps::read_or_make(second, path, draw).made);
}

TEST_CASE("secrets: while a secret is drawn there is no file, though one could be made") {
  made_up_disk disk;
  bool drawn = false;
  (void)steps::read_or_make(disk, path, [&] { // a person who ends the program here leaves nothing
    drawn = true;
    CHECK_EQ(disk.names.size(), 0u);
    CHECK_EQ(disk.done.back(), "who_can");
    return secrets::bytes(4);
  });
  CHECK(drawn);
}

TEST_CASE("secrets: a secret is returned when its name is on the disk, whoever made it") {
  // The first program ends, or is slow, when its file has the name and the folder is not written.
  for (const bool key : {false, true}) {
    made_up_disk disk;
    drawing first{.text = "first"}, second{.text = "second"};
    int steps_of_all = 0;
    {
      made_up_disk whole;
      (void)read_or_make(whole, first);
      steps_of_all = whole.calls;
      CHECK_EQ(whole.done.back(), "flush_name");
    }
    disk.cut_at = steps_of_all;
    try {
      (void)read_or_make(disk, first);
      CHECK(false);
    } catch (const power_cut&) {
    }
    CHECK_EQ(disk.text(path), "first");
    CHECK_EQ(disk.flushed_names.size(), 0u);
    disk.cut_at = 0;
    if (key) {
      const auto got = steps::read_closed(disk, path);
      REQUIRE(got.has_value());
      CHECK_EQ(got->text(), "first");
    } else {
      CHECK_EQ(read_or_make(disk, second), "first");
    }
    disk.names = disk.flushed_names; // the power goes
    CHECK_EQ(read_or_make(disk, second), "first");
  }
  made_up_disk broken;
  broken.put(path, "there");
  drawing draw;
  (void)read_or_make(broken, draw);
  broken.fails_at = 2 * broken.calls; // the last of the same steps
  CHECK(refusal_of([&] { (void)read_or_make(broken, draw); }) == error::perhaps_lost);
}

TEST_CASE("secrets: replace changes the file that a link leads to, and the link stays") {
  made_up_disk disk;
  disk.links[std::string(path)] = "real/key";
  disk.put("real/key", "old");
  steps::replace(disk, path, content_of("new"), secrets::privacy::required);
  CHECK_EQ(disk.text("real/key"), "new");
  CHECK_EQ(disk.names.size(), 1u);
  CHECK_EQ(disk.links.size(), 1u);
  CHECK(refusal_of([&] { steps::make(disk, path, content_of("x"), secrets::privacy::required); }) ==
        error::already_there);
  drawing draw;
  CHECK_EQ(read_or_make(disk, draw), "new");
  disk.circle = path;
  CHECK(refusal_of([&] {
          steps::replace(disk, path, content_of("x"), secrets::privacy::required);
        }) == error::cannot_write);
  CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::cannot_read);
  CHECK_EQ(draw.times, 0);
}

TEST_CASE("secrets: a folder where others may write gets no secret, and none is taken from it") {
  made_up_disk disk;
  disk.folder = known::yes;
  drawing draw;
  CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::folder_is_open);
  CHECK_EQ(draw.times, 0);
  CHECK(refusal_of([&] {
          steps::replace(disk, path, content_of("x"), secrets::privacy::required);
        }) == error::folder_is_open);
  CHECK_EQ(disk.names.size(), 0u);
  disk.put(path, "mine");
  CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::folder_is_open);
  // `read` says it, and leaves it to the program.
  const auto there = steps::read(disk, path, secrets::most_secret);
  REQUIRE(there.has_value());
  CHECK(there->others_can_read == known::no && there->others_can_write == known::yes);
  CHECK(there->because == error::folder_is_open);
  std::vector<std::byte> room(9);
  CHECK(steps::read(disk, path, std::span(room))->others_can_write == known::yes);
  CHECK(steps::read(disk, path, std::span(room))->because == error::folder_is_open);
  // The file's own rights come first: that is the nearer thing to mend.
  disk.put(path, "mine", {known::yes, known::no, error::somebody_elses});
  CHECK(steps::read(disk, path, secrets::most_secret)->because == error::somebody_elses);
  CHECK(steps::read(disk, path, std::span(room))->because == error::somebody_elses);
  CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::somebody_elses);
  disk.put(path, "mine", {known::yes, known::no, error::no_rights_here});
  CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::no_rights_here);
  disk.folder = known::not_known;
  disk.put(path, "mine");
  CHECK_EQ(read_or_make(disk, draw), "mine");
}

TEST_CASE("secrets: what an ended program left goes with the next call that may write") {
  made_up_disk disk;
  const std::vector<std::string> once{std::string(path)};
  drawing draw;
  (void)read_or_make(disk, draw);
  CHECK(std::exchange(disk.swept, {}) == once);
  (void)read_or_make(disk, draw);
  CHECK(std::exchange(disk.swept, {}) == once);
  steps::replace(disk, path, content_of("x"), secrets::privacy::required);
  CHECK(std::exchange(disk.swept, {}) == once);
  (void)steps::read(disk, path, secrets::most_secret);
  (void)steps::read_closed(disk, path);
  CHECK(disk.swept.empty());

  using secrets::new_name::is_one;
  const std::string beside =
      "key" + secrets::new_name::drawn<char>(std::array<std::byte, 8>{
                  std::byte{0x01}, std::byte{0x23}, std::byte{0x45}, std::byte{0x67},
                  std::byte{0x89}, std::byte{0xab}, std::byte{0xcd}, std::byte{0xef}});
  CHECK_EQ(beside, "key.0123456789abcdef.new");
  CHECK(is_one<char>(beside, "key"));
  for (const std::string_view no :
       {"key", "key.new", "kex.0123456789abcdef.new", "key-0123456789abcdef.new",
        "key.0123456789abcdeg.new", "key.0123456789ABCDEF.new", "key.0123456789abcdef.old",
        "key.0123456789abcdef.new2", "key.123456789abcdef.new", "keys.0123456789abcdef.new"})
    CHECK(!is_one<char>(no, "key"));
}

TEST_CASE("secrets: the name of a program or a file is one name") {
  for (const std::string_view no : {"", ".", "..", "a/b", "a\\b", "c:", "a\nb"})
    CHECK(thrown_kind([&] { steps::check_one_name(no); }) == "invalid_argument");
  steps::check_one_name("garage.code");
  steps::check_one_name("T\xc3\xbcr..");
}

template <class Rights>
concept opens_a_key = requires(Rights rights) { secrets::read_key<int>(path, rights); };

TEST_CASE("secrets: who may use it with this user is said in the call, and nobody else may") {
  CHECK(opens_a_key<secrets::with_group_t>);
  CHECK(!opens_a_key<secrets::privacy>); // nor if_possible, so: a key is not locked already
  const secrets::rights both{known::yes, known::yes, error::given_to_others};
  constexpr auto with_group = secrets::privacy::with_group;
  drawing draw;
  for (const bool only_the_group : {true, false}) {
    made_up_disk disk;
    disk.only_the_group = only_the_group;
    disk.folder = known::yes;
    disk.new_files = both;
    const auto got = [&] {
      return std::string(steps::read_or_make(disk, path, draw, with_group).content.text());
    };
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::no_rights_here);
    if (only_the_group) {
      const std::string first = got();
      CHECK_EQ(got(), first);
      CHECK_EQ(steps::read_closed(disk, path, true)->text(), first);
      CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::given_to_others);
      steps::replace(disk, path, content_of("new"), with_group);
      CHECK_EQ(got(), "new");
    } else {
      CHECK(refusal_of([&] { (void)got(); }) == error::no_rights_here);
      disk.put(path, "theirs", both);
      CHECK(refusal_of([&] { (void)got(); }) == error::given_to_others);
      CHECK(refusal_of([&] { (void)steps::read_closed(disk, path, true); }) ==
            error::given_to_others);
    }
  }
}

TEST_CASE("secrets: a new file that somebody swept is made once more, and no third time") {
  for (const int times : {1, 2}) {
    made_up_disk disk;
    int left = times;
    std::function<void()> sweep = [&] {
      std::erase_if(disk.names, [](const auto& one) { return one.first.ends_with(".new"); });
      if (--left > 0)
        disk.before_name = sweep;
    };
    disk.before_name = sweep;
    const auto why =
        refusal_of([&] { steps::make(disk, path, content_of("x"), secrets::privacy::required); });
    CHECK(times == 1 ? !why.any : why == error::cannot_write);
    CHECK_EQ(disk.text(path), times == 1 ? "x" : "none");
    CHECK_EQ(disk.names.size(), times == 1 ? 1u : 0u);
  }
}

TEST_CASE("secrets: what is there and is no good is refused, and never written over") {
  const secrets::rights read{known::yes, known::no}, change{known::no, known::yes};
  const secrets::rights not_known{known::not_known, known::not_known};
  drawing draw;
  for (const auto who : {read, change}) {
    made_up_disk disk;
    disk.put(path, "theirs", who);
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::others_can_use);
    CHECK_EQ(disk.text(path), "theirs");
    // `read` leaves it to the program.
    const auto there = steps::read(disk, path, secrets::most_secret);
    REQUIRE(there.has_value());
    CHECK_EQ(there->content.text(), "theirs");
    CHECK(there->others_can_read == who.others_can_read);
    CHECK(there->others_can_write == who.others_can_write);
  }
  {
    made_up_disk disk;
    disk.put(path, "mine", not_known);
    CHECK_EQ(read_or_make(disk, draw), "mine");
  }
  {
    made_up_disk disk;
    disk.put(path, "");
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::empty);
    CHECK_EQ(disk.text(path), "");
    CHECK_EQ(disk.names.size(), 1u);
  }
  {
    made_up_disk disk;
    disk.links[std::string(path)] = "nothing";
    draw.times = 0;
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::cannot_read);
    CHECK_EQ(disk.names.size(), 0u);
    CHECK_EQ(draw.times, 0);
    // One that comes in between: nothing takes its place.
    disk.links.clear();
    disk.before_name = [&] { disk.links[std::string(path)] = "nothing"; };
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::cannot_read);
    CHECK_EQ(disk.names.size(), 0u);
    CHECK_EQ(disk.links.size(), 1u);
  }
}

TEST_CASE("secrets: a disk that knows no rights gets no secret") {
  for (const secrets::rights who :
       {secrets::rights{known::yes, known::no}, secrets::rights{known::no, known::yes}}) {
    made_up_disk disk;
    disk.new_files = who;
    drawing draw;
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::no_rights_here);
    CHECK_EQ(draw.times, 0);
    CHECK(refusal_of([&] {
            steps::make(disk, path, content_of("x"), secrets::privacy::required);
          }) == error::no_rights_here);
    CHECK(refusal_of([&] {
            steps::replace(disk, path, content_of("x"), secrets::privacy::required);
          }) == error::no_rights_here);
    CHECK_EQ(disk.names.size(), 0u);
    steps::make(disk, path, content_of("x"), secrets::if_possible);
    steps::replace(disk, path, content_of("y"), secrets::if_possible);
    CHECK_EQ(disk.text(path), "y");
  }
  made_up_disk disk;
  disk.new_files = {known::not_known, known::not_known};
  drawing draw;
  CHECK_EQ(read_or_make(disk, draw), "drawn");
}

TEST_CASE("secrets: a call that fails anywhere leaves nothing behind, and says why") {
  for (const bool full : {false, true}) {
    int failed = 0;
    for (int at = 1;; ++at) {
      made_up_disk disk;
      disk.fails_at = at;
      disk.fails_with = full ? outcome::full : outcome::failed;
      drawing draw;
      const refused why = refusal_of([&] { (void)read_or_make(disk, draw); });
      if (disk.calls < at)
        break;
      const std::string what = disk.done[static_cast<std::size_t>(at) - 1];
      CHECK(!disk.names.contains("key.new"));
      if (what == "who_can") { // not known, so it goes on
        CHECK(!why.any);
        continue;
      }
      ++failed;
      if (what == "flush_name") {
        CHECK(why == error::perhaps_lost);
        CHECK_EQ(disk.text(path), "drawn");
        continue;
      }
      CHECK(why == (what == "open" ? error::cannot_read
                    : full         ? error::disk_full
                                   : error::cannot_write));
      CHECK_EQ(disk.names.size(), 0u);
    }
    // open, make_beside twice, write, flush, give_name, flush_name.
    CHECK_EQ(failed, 7);
  }
  // A name that is too long is no matter of the folder's.
  made_up_disk longer;
  longer.fails_at = 2;
  longer.fails_with = outcome::too_long;
  drawing never;
  CHECK(refusal_of([&] { (void)read_or_make(longer, never); }) == error::name_too_long);
  // Reading.
  for (int at : {1, 3, 4}) {
    made_up_disk disk;
    disk.put(path, "there");
    disk.fails_at = at;
    drawing draw;
    CHECK(refusal_of([&] { (void)read_or_make(disk, draw); }) == error::cannot_read);
    CHECK_EQ(draw.times, 0);
  }
  // And what the draw throws.
  made_up_disk disk;
  bool caught = false;
  try {
    (void)steps::read_or_make(disk, path, []() -> secrets::bytes { throw power_cut{}; });
  } catch (const power_cut&) {
    caught = true;
  }
  CHECK(caught);
  CHECK_EQ(disk.names.size(), 0u);
  drawing nothing{.text = ""};
  CHECK(refusal_of([&] { (void)read_or_make(disk, nothing); }) == error::nothing_to_keep);
  CHECK_EQ(disk.names.size(), 0u);
}

TEST_CASE("secrets: a power cut at any step leaves all of it under the name, or the old one") {
  for (const bool old : {false, true}) {
    int cuts = 0;
    for (int at = 1;; ++at) {
      made_up_disk disk;
      if (old)
        disk.put(path, "before");
      disk.cut_at = at;
      try {
        steps::replace(disk, path, content_of("after"), secrets::privacy::required);
        break;
      } catch (const power_cut&) {
        ++cuts;
      }
      // Either set of names may be what the disk has.
      for (const auto* names : {&disk.names, &disk.flushed_names}) {
        const auto there = names->find(path);
        if (there == names->end()) {
          CHECK(!old);
          continue;
        }
        const auto& what = there->second->flushed;
        CHECK(what == content_of("after") || (old && what == content_of("before")));
      }
    }
    CHECK_EQ(cuts, 6);
  }
}

TEST_CASE("secrets: of two programs that make it at once, both have the first one's") {
  made_up_disk disk;
  disk.before_name = [&] {
    drawing other{.text = "the other's"};
    CHECK_EQ(read_or_make(disk, other), "the other's");
  };
  drawing draw;
  CHECK_EQ(read_or_make(disk, draw), "the other's");
  CHECK_EQ(draw.times, 1);
  CHECK_EQ(disk.names.size(), 1u);
  CHECK_EQ(disk.done.back(), "flush_name");
  // A file of others' that comes in between is refused as any.
  made_up_disk second;
  second.before_name = [&] { second.put(path, "x", {known::yes, known::yes}); };
  CHECK(refusal_of([&] { (void)read_or_make(second, draw); }) == error::others_can_use);
}

TEST_CASE("secrets: make refuses a name that is taken, and replace takes it") {
  made_up_disk disk;
  steps::make(disk, path, content_of("first"), secrets::privacy::required);
  CHECK(refusal_of([&] {
          steps::make(disk, path, content_of("second"), secrets::privacy::required);
        }) == error::already_there);
  CHECK_EQ(disk.text(path), "first");
  CHECK_EQ(disk.names.size(), 1u);
  steps::replace(disk, path, content_of("second"), secrets::privacy::required);
  CHECK_EQ(disk.text(path), "second");
  CHECK_EQ(disk.names.size(), 1u);
}

TEST_CASE("secrets: a file is read whole, or up to the room, whatever a read gives") {
  for (const std::size_t at_once : {std::size_t{1}, std::size_t{700}, std::size_t{100'000}})
    for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{4095},
                                   std::size_t{4096}, std::size_t{4097}, std::size_t{9000}}) {
      std::string text(size, 'a');
      for (std::size_t i = 0; i < size; ++i)
        text[i] = static_cast<char>('a' + i % 23);
      made_up_disk disk;
      disk.most_at_once = at_once;
      disk.put(path, text);
      for (const std::size_t most : {size, size + 1, secrets::any_size}) {
        const auto all = steps::read(disk, path, most);
        REQUIRE(all.has_value());
        CHECK(all->content.text() == text);
      }
      if (size != 0) {
        CHECK(refusal_of([&] { (void)steps::read(disk, path, size - 1); }) == error::too_long);
        std::vector<std::byte> room(size - 1);
        const auto part = steps::read(disk, path, std::span(room));
        REQUIRE(part.has_value());
        CHECK_EQ(part->size, size - 1);
      }
      std::vector<std::byte> room(size + 1);
      const auto all = steps::read(disk, path, std::span(room));
      REQUIRE(all.has_value());
      CHECK_EQ(all->size, size);
    }
  made_up_disk disk;
  CHECK(!steps::read(disk, path, secrets::most_secret).has_value());
  CHECK(!steps::read(disk, path, std::span<std::byte>{}).has_value());
}

TEST_CASE("secrets: bytes move, are cut and lengthened, and are erased") {
  static_assert(!std::is_copy_constructible_v<secrets::bytes>);
  secrets::bytes one(content_of("secret"));
  CHECK_EQ(one.text(), "secret");
  CHECK_EQ(one.resized(3).text(), "sec");
  CHECK(one.resized(8).text() == std::string_view("secret\0\0", 8));
  secrets::bytes other = std::move(one);
  CHECK(one.empty()); // NOLINT(bugprone-use-after-move): it promises to be empty
  one = std::move(other);
  CHECK_EQ(one.text(), "secret");
  CHECK(other.empty()); // NOLINT(bugprone-use-after-move)
  auto some = content_of("secret");
  secrets::detail::erase(some);
  CHECK(some == std::vector<std::byte>(6));
}

TEST_CASE("secrets: each error has its usual code") {
  using enum error;
  CHECK(to_errc(not_there) == errc::not_found);
  CHECK(to_errc(already_there) == errc::exists);
  CHECK(to_errc(disk_full) == errc::no_space);
  for (const error one : {empty, too_long})
    CHECK(to_errc(one) == errc::malformed);
  for (const error one : {others_can_use, given_to_others, somebody_elses, folder_is_open})
    CHECK(to_errc(one) == errc::authentication);
  for (const error one : {no_rights_here, no_place, cannot_lock, would_show})
    CHECK(to_errc(one) == errc::unsupported);
  for (const error one : {cannot_read, cannot_write, perhaps_lost, no_answer})
    CHECK(to_errc(one) == errc::io_failure);
  for (const error one :
       {nothing_to_keep, name_too_long, answer_too_long, not_text, several_lines, not_the_same})
    CHECK(to_errc(one) == errc::invalid_argument);
}
