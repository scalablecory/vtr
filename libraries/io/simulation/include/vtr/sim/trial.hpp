// One run of a program in a made-up world: its seed, the rules that must hold in it, and its
// story, which is told when one does not. `search` (search.hpp) makes one for each seed;
// test_bench (test_bench.hpp) is a trial with a world of its own.
//
// The story has a line for each message of the world that watch() names, and for each note.
// Known protocols are told in words (Ethernet, ARP, IP, ICMP, UDP, TCP), other bytes as text
// or in hexadecimal, or as explain() says. TCP's numbers begin with 0 for the SYN; when the
// story begins after it, the first that is heard is 1.
#pragma once

#include <concepts>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sim {

// How many messages the watched world carried, and what happened to them.
struct weather_seen {
  std::uint64_t messages = 0, lost = 0, twice = 0, overtaken = 0, damaged = 0;
  std::uint64_t dropped = 0; // copies that met a full queue, or whose address nobody has
};

namespace detail {
class searching;

// A value as a rule's or a note's text shows it.
struct shown {
  std::string text;
  shown(std::string_view value) : text(value) {}
  shown(const std::string& value) : text(value) {}
  shown(const char* value) : text(value) {}
  shown(bool value) : text(value ? "true" : "false") {}
  shown(std::integral auto value) : text(std::to_string(value)) {}
  shown(double value);
  shown(vtr::time::duration value); // in seconds
  shown(std::byte value);           // in hexadecimal
  template <class T>
    requires std::constructible_from<io::text, const T&>
  shown(const T& address) : text(io::text(address).c_str()) {}
};
// `text` with each value in the place of a "{}"; what has no place follows it.
std::string filled(std::string_view text, std::initializer_list<shown> values);

// A line of the story before it is put into words: what formatting needs, and no more.
struct story_line;
class story;
} // namespace detail

// One run: its seed, its rules and its story, for a world that the test brings.
class trial : private watcher {
public:
  explicit trial(std::uint64_t seed);
  trial(const trial&) = delete;
  trial& operator=(const trial&) = delete;
  virtual ~trial();

  [[nodiscard]] std::uint64_t seed() const noexcept { return seed_; }
  // The trial's own random numbers, for its test to choose with. No draw of a world depends
  // on them.
  rng& dice() noexcept { return dice_; }
  // A time that the seed chooses, from `least` up to `most`, which is not less.
  [[nodiscard]] vtr::time::duration between(vtr::time::duration least,
                                            vtr::time::duration most) noexcept;

  // The run ends here when `holds` is false: the rule and the story are printed, and nothing
  // after this call runs, no destructor either. `rule` says what must be true, with a "{}"
  // for each of `values`: must(got == size, "all of it arrives: {} of {}", got, size).
  template <class... Values>
  void must(bool holds, std::string_view rule, const Values&... values) {
    asked_ = true;
    own_rule(holds, rule, values...);
  }
  // A line of the story, for what no message shows: note("page {} is saved", page).
  template <class... Values>
  void note(std::string_view text, const Values&... values) {
    note_line(detail::filled(text, {detail::shown(values)...}));
  }

  // The story is of this world's messages from now on, and of no other's. test_bench does it
  // for its own. A world in which nobody says anything is told so.
  void watch(world& where) noexcept;
  // The story's name for an address.
  void name(io::ipv4_endpoint end, std::string_view who);
  void name(const io::mac_address& end, std::string_view who);
  // Says in words what a datagram carries; an empty answer leaves it to the trial.
  void explain(std::function<std::string(std::span<const std::byte>)> words);

protected:
  [[noreturn]] void broken(std::string rule);
  // must(), for a rule that the test did not name.
  template <class... Values>
  void own_rule(bool holds, std::string_view rule, const Values&... values) {
    if (!holds) [[unlikely]]
      broken(detail::filled(rule, {detail::shown(values)...}));
  }
  void note_line(std::string text);
  // Something that a test plans, and whether it came: a good search says in how many runs.
  void plan(std::string_view what) { planned_.try_emplace(std::string(what), false); }
  void happens(std::string_view what);
  // The same run gives the same numbers here, and two that differ nearly always others.
  void fold(std::uint64_t number) noexcept;
  void watch_own(world& where) noexcept; // watch(), but not at the test's wish

private:
  friend class detail::searching;
  bool passed(const passage& p) noexcept override;
  void landed(std::uint64_t number, landing how) noexcept override;
  void ended() noexcept override;
  [[nodiscard]] std::string told(const std::string& rule, bool whole) const;
  void keep_whole_story() noexcept; // from now on, not the latest lines alone

  std::uint64_t seed_;
  std::uint64_t kind_ = 0xcbf29ce484222325ull; // what fold() has made of the run so far
  rng dice_;
  bool asked_ = false;              // the test called must()
  world* world_ = nullptr;          // the one that watch() named, until it ends
  bool watch_asked_ = false;        // the test called watch()
  std::uint64_t first_passage_ = 0; // of that world's, that this trial has heard; 0: none
  weather_seen seen_;
  std::map<std::pair<std::uint64_t, std::uint64_t>, vtr::time::instant>
      last_arrival_;                                 // of a message's first copy, by way
  std::map<std::string, bool, std::less<>> planned_; // and whether it came
  detail::story* story_;                             // owned
  detail::searching* search_ = nullptr;              // whose run this is, or null
};

} // namespace vtr::sim
