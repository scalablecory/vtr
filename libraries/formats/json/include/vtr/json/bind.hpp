// A described type (fields.hpp) read from JSON text and written to a writer, with no
// document tree (decision 0108 items 1 to 7, decision 0110).
//
// `read<T>(text, store)` walks the reader over `text` along T's description: each object
// member matched by name (escapes in the text's names decoded as they compare), converted
// to its member's type, an unknown member skipped (or refused, `refuse_unknown`), and every
// required member checked present. The result is the value, or a `read_failure` with the
// first refusal's code, offset, and the RFC 6901 JSON Pointer of the member it concerns
// (decision 0108 item 5). `read_next<T>(reader, store)` reads the value that comes next from
// a reader that the caller drives, for a list with more elements than there is memory.
//
// Where the values go:
// - a `std::string_view` member borrows the text when the string has no escape and is decoded
//   into `store` when it has one, so `text` must outlive the value;
// - a `std::span<const M>` member is an array of exactly its elements in `store`: they are
//   counted in the text first, so nothing is left behind by growing. No destructor runs in a
//   store, so M is trivially copyable and made without a throw (a view, a number, a struct of
//   such), or the type is not `readable`;
// - `json::bounded<M, N>` holds its elements or characters itself;
// - a `std::string`, `std::vector` or `std::map` takes its own memory, once for each and not
//   more than `most_memory<T>` says (memory.hpp). It is emptied first and never replaced, so
//   one that the struct made with an allocator of its own keeps it.
//
// What is refused, each a value (a peer sends it, decision 0096 item 4): text that is not
// JSON (the reader's codes), `wrong_type` (`null` for a member that is not optional
// included), `missing_member`, `duplicate_member` (in a map too), `unknown_member` (with
// `refuse_unknown`), `not_integer` and `out_of_range` (`number.hpp`), `too_long` (more
// than a `bounded` holds, or than `at_most` says), `unknown_name` (a text that is none of an
// enumeration's names: names.hpp), `too_deep` (nesting past the type's own
// depth plus `extra_depth`, inside a skipped member too), and `overflow` when `store` is
// full. Only a type with a container that takes its own memory can throw: what that
// container throws, `std::bad_alloc` for a heap that is full.
//
// `write(writer, value)` writes a described type as an object in its description's order (an empty
// optional member omitted, or `null` with `null_when_empty`), arrays and any other class that can
// be gone through as arrays, one element at a time, `std::nullopt` elsewhere as `null`. The writer
// records what goes wrong (a full sink, a NaN, an enumeration's value that has no name:
// writer.hpp).
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/json/bounded.hpp>
#include <vtr/json/detail/shapes.hpp>
#include <vtr/json/error.hpp>
#include <vtr/json/fields.hpp>
#include <vtr/json/names.hpp>
#include <vtr/json/number.hpp>
#include <vtr/json/pointer.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/string.hpp>
#include <vtr/json/writer.hpp>

namespace vtr::json {

// Where `read` puts a decoded string, and the elements of a `std::span`: `allocate(bytes,
// align)` returns memory that lives as long as the value read, or nullptr when it is full (an
// arena: `alloc::arena`).
template <class S>
concept string_store = requires(S& s, std::size_t n) {
  { s.allocate(n, n) } noexcept -> std::convertible_to<void*>;
};

namespace detail {

template <class M>
inline constexpr bool is_text = is_text_type<M>::value;

// Whether elements of `E` can lie in a store, where nothing is destroyed.
template <class E>
inline constexpr bool stays_in_store =
    std::is_trivially_copyable_v<E> && std::is_nothrow_default_constructible_v<E>;

// Whether `M` maps to JSON: for reading (`Read`) or writing (fields.hpp's list).
template <class M, bool Read>
consteval bool maps() {
  if constexpr (integer_member<M> || std::same_as<M, double> || std::same_as<M, float> ||
                std::same_as<M, bool> || std::same_as<M, std::string_view> || is_text<M> ||
                growing_text<M> || named<M>) {
    return true;
  } else if constexpr (is_optional<M>::value) {
    return !is_optional<typename M::value_type>::value && maps<typename M::value_type, Read>();
  } else if constexpr (is_bounded<M>::value || is_out_array<M>::value || growing_list<M>) {
    using E = std::remove_cv_t<typename M::value_type>;
    if constexpr (Read && is_out_array<M>::value)
      if (!is_view_array<M>::value || !stays_in_store<E>)
        return false;
    return !is_optional<E>::value && maps<E, Read>();
  } else if constexpr (sorted_map<M>) {
    using E = typename M::mapped_type;
    return !is_optional<E>::value && maps<E, Read>();
  } else if constexpr (described<M>) {
    constexpr auto d = description_of<M>();
    return std::apply(
        [](const auto&... f) {
          return ((std::derived_from<M, typename std::remove_cvref_t<decltype(f)>::owner> &&
                   maps<typename std::remove_cvref_t<decltype(f)>::member_type, Read>()) &&
                  ... && true);
        },
        d.items);
  } else if constexpr (!Read && gone_through<M>) {
    return !is_optional<element_of<M>>::value && maps<element_of<M>, Read>();
  } else {
    return false;
  }
}

// Whether `Test::of<X>` holds for a type X that M's JSON is made of, M itself included.
template <class Test, class M>
consteval bool anywhere() {
  if constexpr (Test::template of<M>)
    return true;
  else if constexpr (is_text<M> || growing_text<M> || std::same_as<M, std::string_view>)
    return false;
  else if constexpr (is_optional<M>::value || is_bounded<M>::value || is_out_array<M>::value ||
                     growing_list<M>)
    return anywhere<Test, std::remove_cv_t<typename M::value_type>>();
  else if constexpr (sorted_map<M> || hashed_map<M>)
    return anywhere<Test, typename M::mapped_type>();
  else if constexpr (described<M>)
    return std::apply(
        [](const auto&... f) {
          return (anywhere<Test, typename std::remove_cvref_t<decltype(f)>::member_type>() || ... ||
                  false);
        },
        description_of<M>().items);
  else
    return false;
}

// A container that takes memory by itself.
struct grows {
  template <class M>
  static constexpr bool of = growing_text<M> || growing_list<M> || sorted_map<M>;
};
// A view of the text or of a store.
struct borrows {
  template <class M>
  static constexpr bool of = std::same_as<M, std::string_view> || is_view_array<M>::value;
};
// A struct that the program's own code makes or moves, a default value from a function that may
// throw for one: read makes one of each and moves it.
struct throws {
  template <class M>
  static constexpr bool of = described<M> && !(std::is_nothrow_default_constructible_v<M> &&
                                               std::is_nothrow_move_constructible_v<M>);
};
struct hashes {
  template <class M>
  static constexpr bool of = hashed_map<M>;
};
struct has_names {
  template <class M>
  static constexpr bool of = named<M>;
};

// How many arrays and objects `M`'s JSON nests at most.
template <class M>
consteval std::size_t depth_of() {
  if constexpr (is_optional<M>::value) {
    return depth_of<typename M::value_type>();
  } else if constexpr (is_text<M> || growing_text<M>) {
    return 0;
  } else if constexpr (is_bounded<M>::value || is_out_array<M>::value || growing_list<M>) {
    return 1 + depth_of<std::remove_cv_t<typename M::value_type>>();
  } else if constexpr (sorted_map<M>) {
    return 1 + depth_of<typename M::mapped_type>();
  } else if constexpr (described<M>) {
    constexpr auto d = description_of<M>();
    return 1 + std::apply(
                   [](const auto&... f) {
                     std::size_t most = 0;
                     const std::size_t each[] = {
                         depth_of<typename std::remove_cvref_t<decltype(f)>::member_type>()..., 0};
                     for (const std::size_t n : each)
                       most = n > most ? n : most;
                     return most;
                   },
                   d.items);
  } else if constexpr (gone_through<M>) {
    return 1 + depth_of<element_of<M>>();
  } else {
    return 0;
  }
}

} // namespace detail

// A type `write` takes (fields.hpp's member types, at the top level too).
template <class T>
concept writable = detail::maps<T, false>();
// A type `read` fills: as writable, without `std::array`, and with a `std::span` only of
// elements that can lie in a store (the top of this file).
template <class T>
concept readable = detail::maps<T, true>();
// A type that holds all that is read into it: no `std::string_view` and no `std::span`.
template <class T>
concept owning = !detail::anywhere<detail::borrows, T>();

// How deep `T`'s JSON nests: a writer of `T` needs at least this `max_depth`.
template <class T>
inline constexpr std::size_t depth = detail::depth_of<T>();

// The levels a reader of `T` allows past `depth<T>`, for unknown members it skips.
inline constexpr std::size_t extra_depth = 16;

// Why `read` refused a text: the first refusal's code, the offset of the token where it
// was found, and the JSON Pointer (RFC 6901) to the member concerned: "" for the whole
// text, the missing member's own pointer for `missing_member`, and the object's or array's
// own pointer when the text breaks where its `,` or close is due (`{"name":"a"` cut off
// there is "", not "/name": that member's value is whole). The pointer is in the
// store; when the store cannot hold it, it is empty and `pointer_lost` is set, as it is by
// `read_next` on a reader that keeps no path.
struct read_failure {
  error code = error::unexpected_end;
  std::size_t offset = 0;
  std::string_view pointer;
  bool pointer_lost = false;
};

// The code's description, but for `overflow`: when reading, it is the store that is full.
constexpr const char* describe(const read_failure& failure) noexcept {
  return failure.code == error::overflow ? "no memory left for the value" : describe(failure.code);
}

// The refusal of a type that has an enumeration in it, wherever: with the names that there
// are when a text was none of them (`unknown_name`), as "debug, info, error"; else empty. The
// names are the program's own and stay.
struct named_read_failure : read_failure {
  std::string_view names;
};

// What `read` returns: its error is a `read_failure`, or a `named_read_failure` when T has an
// enumeration.
template <class T>
using read_result = std::expected<T, std::conditional_t<detail::anywhere<detail::has_names, T>(),
                                                        named_read_failure, read_failure>>;

// Whether reading a `T` cannot throw: it has no container that takes memory by itself, and no
// struct whose own code may throw when one is made or moved.
template <class T>
inline constexpr bool reads_without_throw =
    !detail::anywhere<detail::grows, T>() && !detail::anywhere<detail::throws, T>();

// Reads `text` (one whole JSON text) as a `T`: the header comment says how. `text` and
// `store`'s memory must outlive the value (its `std::string_view` and `std::span` members
// borrow them). Throws: what a container of `T` that takes its own memory throws, and what
// making a struct of `T` with its default values does.
template <readable T, string_store S>
[[nodiscard]] read_result<T> read(std::string_view text, S& store) noexcept(reads_without_throw<T>);

// Reads the value that comes next in `in` as a `T`: the member's after `find` or a key, the
// next element after `more`. Then `in` stands behind it, or after a refusal somewhere in it,
// where nothing more can be read. A refusal's offset is that in the whole text; its pointer
// needs a reader that tracks its path. `in` has room for `depth<T>` levels below its own, or
// the refusal is `too_deep`. The text and `store` must outlive the value, as for `read`.
template <readable T, reader_options Options, string_store S>
[[nodiscard]] read_result<T> read_next(basic_reader<Options>& in,
                                       S& store) noexcept(reads_without_throw<T>);

// Writes `value` with `out` (the header comment says how).
template <writable V, sink Sink, writer_options Options>
void write(basic_writer<Sink, Options>& out, const V& value) noexcept;

} // namespace vtr::json

#include <vtr/json/detail/bind_read.hpp>
#include <vtr/json/detail/bind_write.hpp>
