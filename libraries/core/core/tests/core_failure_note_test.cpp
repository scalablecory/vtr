// vtr/core/failure_note.hpp: what comes out of a note is what went in: each of vtr's kinds with its
// code, domain and detail, and the words of any other exception. A bad_alloc ends the program.
#include <exception>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/core/failure_note.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace lamp {
enum class error : std::uint8_t { dark = 1, hot };
constexpr auto errors_of(error) noexcept {
  return vtr::list_errors<error>(
      "lamp", {{error::dark, "the lamp is dark"}, {error::hot, "the lamp is hot"}});
}
constexpr vtr::errc to_errc(error) noexcept { return vtr::errc::exists; }
} // namespace lamp

namespace {

template <class Thrown>
vtr::failure_note note_of(const Thrown& it) {
  void (*volatile fails)(const Thrown&) = [](const Thrown& thrown) { throw thrown; };
  try {
    fails(it);
  } catch (...) {
    return vtr::failure_note::of_current();
  }
  return {};
}

template <class Kind>
bool comes_back() {
  void (*volatile fails)() = [] { vtr::raise<Kind>(lamp::error::hot); };
  vtr::failure_note note;
  try {
    fails();
  } catch (...) {
    note = vtr::failure_note::of_current();
  }
  try {
    note.raise();
  } catch (const Kind& thrown) {
    return thrown.is(lamp::error::hot) && thrown.code() == vtr::errc::exists &&
           thrown.what() == std::string_view("the lamp is hot");
  } catch (...) {
    return false;
  }
}

// What the exception that comes out of `note` says, if it is a runtime_error.
std::string words(const vtr::failure_note& note) {
  try {
    note.raise();
  } catch (const std::runtime_error& thrown) {
    return thrown.what();
  } catch (...) {
    return "something else";
  }
}

} // namespace

TEST_CASE("each of vtr's kinds comes out of a note as it went in") {
  CHECK(comes_back<vtr::io_failure>());
  CHECK(comes_back<vtr::connection_failure>());
  CHECK(comes_back<vtr::protocol_failure>());
  CHECK(comes_back<vtr::malformed_data>());
  CHECK(comes_back<vtr::authentication_failure>());
  CHECK(comes_back<vtr::state_conflict>());
  CHECK(comes_back<vtr::invalid_argument>());
  CHECK(comes_back<vtr::out_of_space>());
}

TEST_CASE("a note without a library's code gives the plain code back") {
  const auto note = note_of(vtr::state_conflict(vtr::errc::address_in_use));
  bool right = false;
  try {
    note.raise();
  } catch (const vtr::state_conflict& thrown) {
    right = thrown.is(vtr::errc::address_in_use) && thrown.domain() == nullptr;
  }
  CHECK(right);
}

TEST_CASE("a note says whether something was thrown") {
  CHECK(!vtr::failure_note());
  CHECK(static_cast<bool>(note_of(std::logic_error("no bulb in it"))));
}

TEST_CASE("a bad_alloc is not noted: it ends the program") {
  CHECK(vtr::testing::panics_saying("out of memory: operator new",
                                    [] { (void)note_of(std::bad_alloc()); }));
}

TEST_CASE("of another exception a note keeps the words, as far as they fit") {
  CHECK(words(note_of(std::logic_error("no bulb in it"))) == "no bulb in it");
  const std::string most(vtr::failure_note::most_words, 'x');
  CHECK(words(note_of(std::logic_error(most))) == most);
  CHECK(words(note_of(std::logic_error(most + "y"))) == most);
  CHECK(words(note_of(7)) == "an exception that is no std::exception");
}
