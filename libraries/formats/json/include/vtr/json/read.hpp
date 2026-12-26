// A JSON text read in one call, for a program with a heap (decision 0255 items 2 to 7):
//
//   const auto wanted = json::read<settings>(text);
//   if (!wanted)
//     std::println("{}:{}", file, json::explain(text, wanted.error()));
//
// `read_at` reads one value deep in a text, `each` a list of any length one element at a
// time. All three give a `std::expected` whose error is a `mistake`, which owns what it
// says. The type read owns all that it holds (bind.hpp's `owning`), so nothing borrows the
// text or a store after the call. The whole text is always checked, also behind the value.
//
// A text that is refused is a value: a stranger wrote it. When the heap is full the
// containers throw `std::bad_alloc`, which these calls let through.
#pragma once

#include <concepts>
#include <cstddef>
#include <expected>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/json/bind.hpp>
#include <vtr/json/place.hpp>

namespace vtr::json {

// Why a text was refused, and where. It points at nothing.
struct mistake {
  error code = error::unexpected_end;
  std::size_t offset = 0; // in the text, in bytes
  // As an editor counts, from 1: `place_of(text, offset)`.
  std::size_t line = 1;
  std::size_t column = 1;
  std::string pointer; // the JSON Pointer (RFC 6901) of the member, as in a `read_failure`
  // The names that there are, when a text was none of an enumeration's (`unknown_name`), as
  // "debug, info, error"; they are the program's own and stay.
  std::string_view names;

  mistake() = default;
  // From a refusal of `read(text, store)`, for `explain`.
  mistake(std::string_view text, const read_failure& why);
  template <std::same_as<named_read_failure> Failure> // a template: `{code, ...}` is no Failure
  mistake(std::string_view text, const Failure& why)
      : mistake(text, static_cast<const read_failure&>(why)) {
    names = why.names;
  }
};

namespace detail {
// The text's levels above a T that `read_at` and `each` can go down.
inline constexpr std::size_t levels_above = 64;

// The reader of `read_at` and `each` on its way to a value and from it to the text's end, with
// at most `Above` levels above a T.
template <class T, std::size_t Above = levels_above>
class seeker {
public:
  using reader_type = basic_reader<reader_options{.max_depth = Above + depth_of<T>() + extra_depth,
                                                  .track_path = true}>;

  // `text` must outlive the seeker.
  seeker(std::string_view text, std::string_view pointer);

  // Goes to the value that the pointer names: true with its first token as the current one,
  // false after a refusal, which `why()` has then.
  bool seek();
  // Reads the current value.
  std::expected<T, mistake> take();
  // Checks the rest of the text, and that no name on the way comes again: false after a
  // refusal.
  bool finish();
  [[nodiscard]] reader_type& in() noexcept { return in_; }
  // The refusal of `seek`, `finish` or the reader.
  [[nodiscard]] mistake why();

private:
  bool missing(std::size_t offset);

  std::string_view text_;
  std::string_view pointer_;
  reader_type in_;
  std::vector<std::string> names_; // the pointer's steps, decoded
  bool names_nothing_ = false;     // the pointer is no JSON Pointer
  // The refusal that is not the reader's: a value that is not there, a name that comes again.
  bool missing_ = false;
  bool again_ = false;
  std::size_t missing_at_ = 0; // where the value would be: the last container on the way
};

// The compiler's message names this call, and with it the struct and its member's type.
template <class Struct, class Member>
consteval void check_member() {
  if constexpr (described<Member>)
    std::apply(
        [](const auto&... f) {
          (check_member<Member, typename std::remove_cvref_t<decltype(f)>::member_type>(), ...);
        },
        description_of<Member>().items);
  else if constexpr (std::is_enum_v<Member>)
    static_assert(named<Member>,
                  "json::read: an enumeration needs its names beside it: constexpr auto "
                  "json_names(level) { return json::names(\"debug\", level::debug, ...); }");
  else
    static_assert(readable<Member>, "json::read: no JSON is read into this member's type");
}

template <class T>
consteval void check_one_call() {
  static_assert(!anywhere<hashes, T>(),
                "json::read: a std::unordered_map finds its names by a hash that a stranger can "
                "make collide; take a std::map");
  if constexpr (!anywhere<hashes, T>() && !readable<T>)
    check_member<T, T>();
  static_assert(anywhere<hashes, T>() || readable<T>,
                "json::read: the type has a member that no JSON is read into; json/fields.hpp "
                "lists what can be");
  static_assert(!readable<T> || owning<T>,
                "json::read(text): a std::string_view or std::span member needs memory that "
                "outlives the call; take a std::string or std::vector, or call "
                "json::read<T>(text, arena)");
}
} // namespace detail

// Reads `text`, one whole JSON text, as a T (the top of this file).
// Throws: what T's containers throw, `std::bad_alloc` when the heap is full.
template <class T>
[[nodiscard]] std::expected<T, mistake> read(std::string_view text);

// Reads the value in `text` that `pointer` names, a JSON Pointer (RFC 6901): "" for the
// whole text, "/now/temperature" for a member of a member, "/hours/0" for the first element
// of a list, "~1" for a "/" in a name and "~0" for a "~". `missing_member` when there is no
// such value, or no such pointer; `duplicate_member` when a name on the way is there twice.
// Of what is not on the way only the grammar is checked. At most 64 levels lie above the
// value (`too_deep`). Throws: as `read`.
template <class T>
[[nodiscard]] std::expected<T, mistake> read_at(std::string_view text, std::string_view pointer);

// The elements of the list that `pointer` names, one after another, with memory for one:
//
//   for (const auto& next : json::each<hour>(answer, "/hours"))
//     if (!next)
//       return complain(json::explain(answer, next.error()));
//
// Each round has a `std::expected<T, mistake>`, and one with a mistake is the last. When the
// list has ended the rest of the text is checked, and a mistake there is one more round; so a
// loop that saw none has seen a whole, good text. What it did before that may have to be
// undone. A list that is not there is a mistake, an empty one no round at all.
//
// One pass: the text is read as the loop goes. `text` must outlive the range. begin() and ++
// throw as `read` does.
template <class T>
class each {
public:
  class iterator;

  explicit each(std::string_view text, std::string_view pointer = "") : way_(text, pointer) {
    detail::check_one_call<T>();
  }
  // A text that ends with this line: the loop would read what is gone.
  template <class S>
    requires(!std::is_lvalue_reference_v<S> && detail::growing_text<std::remove_const_t<S>>)
  explicit each(S&& text, std::string_view pointer = "") = delete;
  each(const each&) = delete;
  each& operator=(const each&) = delete;

  [[nodiscard]] iterator begin();
  [[nodiscard]] std::default_sentinel_t end() const noexcept { return {}; }

private:
  enum class state : unsigned char { fresh, element, last, done };
  void step();
  void end_with(mistake why);

  detail::seeker<T, detail::levels_above + 1> way_; // one for the list itself
  std::expected<T, mistake> now_{}; // the round's element, or the mistake that ends the loop
  state state_ = state::fresh;
};

// Where a loop over an `each` is.
template <class T>
class each<T>::iterator {
public:
  using value_type = std::expected<T, mistake>;
  using difference_type = std::ptrdiff_t;
  using iterator_concept = std::input_iterator_tag;

  explicit iterator(each& from) noexcept : from_(&from) {}
  [[nodiscard]] const value_type& operator*() const noexcept { return from_->now_; }
  [[nodiscard]] const value_type* operator->() const noexcept { return &from_->now_; }
  iterator& operator++() {
    from_->step();
    return *this;
  }
  void operator++(int) { from_->step(); }
  friend bool operator==(const iterator& at, std::default_sentinel_t) noexcept {
    return at.from_->state_ == state::done;
  }

private:
  each* from_;
};

// A mistake as a text for a person, to put behind a file's name and a ":":
//
//   5:30: value of the wrong type (/folders/1/skip)
//       {"path": "/etc", "skip": "*.tmp"}
//                                ^
//
// The text may be a stranger's: at most 72 characters of its line are shown, those around the
// mistake, and 72 of the pointer; whatever is not printable is a "?" (a tab a space), so nothing in
// it can speak to a terminal. The names of an enumeration are the program's own and come as they
// are: "2:12: none of the names debug, info, error (/level)". The mark is under the right character
// where each is one column wide. A line that is empty is not shown, nor a mark under it. `text` is
// the text that was read.
[[nodiscard]] std::string explain(std::string_view text, const mistake& why);

} // namespace vtr::json

#include <vtr/json/detail/read_impl.hpp>
