// `json::read`'s walk (bind.hpp): a reader with a path, driven along a type's description.
#pragma once

#include <cstddef>
#include <expected>
#include <new>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/json/bind.hpp>

namespace vtr::json::detail {

// The number of members `M`'s description names. binder::object sizes its arrays and index
// packs with this qualified name, never a local constant: GCC 14.2 crashes instantiating it
// when the local's name is also a function at namespace scope in the program
// (research/gcc14-ice-shadowed-constant.md; `json_fields_test` declares such functions).
template <class M>
inline constexpr std::size_t member_count = description_of<M>().size;

// The fewest bytes of JSON text that an `M` is read from.
template <class M>
consteval std::size_t shortest_text() {
  if constexpr (std::same_as<M, bool>) {
    return 4; // true
  } else if constexpr (std::same_as<M, std::string_view> || is_text<M> || growing_text<M>) {
    return 2;
  } else if constexpr (named<M>) {
    std::size_t shortest = no_limit;
    for (const auto& entry : names_of<M>.entries)
      shortest = entry.name.size() < shortest ? entry.name.size() : shortest;
    return shortest + 2;
  } else if constexpr (is_optional<M>::value) {
    constexpr std::size_t held = shortest_text<typename M::value_type>();
    return held < 4 ? held : 4; // null
  } else if constexpr (is_bounded<M>::value || is_out_array<M>::value || growing_list<M> ||
                       sorted_map<M>) {
    return 2;
  } else if constexpr (described<M>) {
    std::size_t bytes = 2;
    std::size_t members = 0;
    std::apply(
        [&](const auto&... f) {
          (
              [&] {
                using held = typename std::remove_cvref_t<decltype(f)>::member_type;
                if (is_optional<held>::value || f.keeps_default)
                  return;
                bytes += f.name.size() + 3 + shortest_text<held>() + (members > 0 ? 1 : 0);
                ++members;
              }(),
              ...);
        },
        description_of<M>().items);
    return bytes;
  } else {
    return 1; // a digit
  }
}

// How many elements the array has whose text after its `[` begins `rest`, counted by its
// commas; no element is checked. In a text that is no JSON the count says nothing, but no
// element that `next()` accepts goes uncounted.
constexpr std::size_t count_elements(std::string_view rest) noexcept {
  std::size_t at = 0;
  while (at < rest.size() &&
         (rest[at] == ' ' || rest[at] == '\n' || rest[at] == '\r' || rest[at] == '\t'))
    ++at;
  if (at == rest.size() || rest[at] == ']')
    return 0;
  std::size_t commas = 0;
  std::size_t open = 0;
  for (; at < rest.size(); ++at) {
    const char c = rest[at];
    if (c == '"') { // to the closing quote
      for (++at; at < rest.size() && rest[at] != '"'; ++at)
        if (rest[at] == '\\')
          ++at;
    } else if (c == '[' || c == '{') {
      ++open;
    } else if (c == ']' || c == '}') {
      if (open == 0)
        break;
      --open;
    } else if (c == ',' && open == 0) {
      ++commas;
    }
  }
  return commas + 1;
}

// How many bytes `raw` decodes to.
constexpr std::size_t decoded_size(std::string_view raw) noexcept {
  std::size_t size = 0;
  const char* p = raw.data();
  const char* const end = raw.data() + raw.size();
  while (p < end) {
    if (*p != '\\') {
      ++p;
      ++size;
      continue;
    }
    const auto e = parse_escape(p, end);
    if (!e.has_value())
      return raw.size(); // not from the reader
    char bytes[4] = {};
    size += encode_utf8(e->code_point, bytes);
    p += e->length;
  }
  return size;
}

// Whether `Limit` says something of an `M`: it has elements, names or bytes to count.
template <class M>
consteval bool has_length() {
  if constexpr (is_optional<M>::value)
    return has_length<typename M::value_type>();
  else
    return std::same_as<M, std::string_view> || is_bounded<M>::value || is_view_array<M>::value ||
           growing_text<M> || growing_list<M> || sorted_map<M>;
}

// One read: the reader, the store for decoded strings, and the first refusal. `Reader` is a
// reader of its own over the whole text, or a reference to the caller's.
template <class T, class Store,
          class Reader = basic_reader<reader_options{.max_depth = depth_of<T>() + extra_depth,
                                                     .track_path = true}>>
class binder {
public:
  using reader_type = std::remove_reference_t<Reader>;
  static constexpr bool quiet = reads_without_throw<T>;

  // `text` and `store` must outlive the binder and what it reads.
  binder(std::string_view text, Store& store) noexcept : r_(text), store_(store) {}
  // Reads on with the caller's reader, which must outlive the binder too.
  binder(reader_type& in, Store& store) noexcept
    requires std::is_reference_v<Reader>
      : r_(in), store_(store) {}

  read_result<T> run() noexcept(quiet) {
    T out{};
    (void)r_.next();
    if (value(out)) {
      if (r_.next() == token::end)
        return out;
      fail_reader(); // only an error follows a whole value, never another token
    }
    return std::unexpected(failure());
  }

  // Reads the value whose first token is the caller's reader's current one, and ends that
  // reader when it is refused.
  read_result<T> run_here() noexcept(quiet) {
    T out{};
    if (value(out))
      return out;
    const failure_type why = failure();
    r_.refuse(code_);
    return std::unexpected(why);
  }

private:
  using failure_type = typename read_result<T>::error_type;
  static constexpr bool with_names = std::same_as<failure_type, named_read_failure>;
  struct no_names {};

  bool fail(error code) noexcept {
    code_ = code;
    return false;
  }
  bool fail_reader() noexcept {
    code_ = *r_.failure();
    return false;
  }

  // Reads the value whose first token is the reader's current one into `out`, which has at
  // most `Limit` elements, names or bytes.
  template <std::size_t Limit = no_limit, class M>
  bool value(M& out) noexcept(quiet) {
    static_assert(Limit == no_limit || has_length<M>(),
                  "json::at_most: a member that is a text, a list or a map");
    const token first = r_.current();
    if (first == token::error)
      return fail_reader();
    if constexpr (is_optional<M>::value) {
      if (first == token::null) {
        out.reset();
        return true;
      }
      if (!out.has_value())
        out.emplace();
      return value<Limit>(*out);
    } else if constexpr (std::same_as<M, bool>) {
      if (first != token::literal_true && first != token::literal_false)
        return fail(error::wrong_type);
      out = first == token::literal_true;
      return true;
    } else if constexpr (integer_member<M> || std::same_as<M, double> || std::same_as<M, float>) {
      if (first != token::number)
        return fail(error::wrong_type);
      std::expected<M, error> n{};
      if constexpr (std::same_as<M, double>)
        n = to_double(r_.text());
      else if constexpr (std::same_as<M, float>)
        n = to_float(r_.text());
      else
        n = to_integer<M>(r_.text());
      if (!n.has_value())
        return fail(n.error());
      out = *n;
      return true;
    } else if constexpr (std::same_as<M, std::string_view> || is_text<M> || growing_text<M>) {
      if (first != token::string)
        return fail(error::wrong_type);
      if constexpr (Limit != no_limit)
        if (r_.text().size() > Limit && decoded_size(r_.text()) > Limit)
          return fail(error::too_long);
      return text(out);
    } else if constexpr (named<M>) {
      if (first != token::string)
        return fail(error::wrong_type);
      for (const auto& entry : names_of<M>.entries)
        if (raw_equals(r_.text(), entry.name)) {
          out = entry.value;
          return true;
        }
      names_ = std::string_view(joined_names<M>.data(), joined_names<M>.size());
      return fail(error::unknown_name);
    } else if constexpr (is_bounded<M>::value || is_view_array<M>::value || growing_list<M>) {
      if (first != token::begin_array)
        return fail(error::wrong_type);
      return array<Limit>(out);
    } else if constexpr (sorted_map<M>) {
      if (first != token::begin_object)
        return fail(error::wrong_type);
      return map<Limit>(out);
    } else {
      if (first != token::begin_object)
        return fail(error::wrong_type);
      return object(out);
    }
  }

  // A string token: borrowed when it has no escape, else decoded into the store.
  bool text(std::string_view& out) noexcept {
    if (!r_.escaped()) {
      out = r_.text();
      return true;
    }
    const std::size_t size = r_.text().size(); // decoding never lengthens
    char* const at = static_cast<char*>(store_.allocate(size, 1));
    if (at == nullptr)
      return fail(error::overflow);
    const auto decoded = r_.string_value(std::span<char>(at, size));
    if (!decoded.has_value()) // the reader checked the escapes and `size` suffices
      return fail(decoded.error());
    out = *decoded;
    return true;
  }
  // The same decoded into the member itself.
  template <std::size_t N>
  bool text(bounded<char, N>& out) noexcept {
    const auto decoded = unescape(r_.text(), out.storage());
    if (!decoded.has_value()) // the reader checked the escapes: only the room is left
      return fail(error::too_long);
    out.resize(decoded->size(), true);
    return true;
  }
  // The same into a text that takes its memory once, for the bytes it will hold.
  template <growing_text M>
  bool text(M& out) {
    const std::string_view raw = r_.text();
    if (!r_.escaped()) {
      out.assign(raw.data(), raw.size());
      return true;
    }
    const std::size_t size = decoded_size(raw);
    out.clear();
    out.resize(size);
    (void)unescape(raw, std::span<char>(out.data(), size));
    return true;
  }

  // Room for the elements of the array that has just begun: as many as the text has commas
  // for and bytes for, and one more, so that an element with too few bytes is still read and
  // refused for what it is; never more than `Limit`.
  template <std::size_t Limit, class E>
  [[nodiscard]] std::size_t elements_ahead() const noexcept {
    const std::string_view rest = r_.rest();
    std::size_t n = count_elements(rest);
    const std::size_t fit = (rest.size() + 1) / (shortest_text<E>() + 1) + 1;
    n = n < fit ? n : fit;
    return n < Limit ? n : Limit;
  }

  // An array after its `[`: each element into the next slot, refused past the capacity.
  template <std::size_t Limit, class M>
  bool array(M& out) noexcept(quiet) {
    if constexpr (is_view_array<M>::value)
      return array_in_store<Limit>(out);
    else
      return array_in_member<Limit>(out);
  }
  template <std::size_t Limit, class M>
  bool array_in_member(M& out) noexcept(quiet) {
    out.clear();
    if constexpr (growing_list<M>)
      if (const std::size_t n = elements_ahead<Limit, typename M::value_type>(); n > 0)
        out.reserve(n);
    for (;;) {
      const token t = r_.next();
      if (t == token::end_array)
        return true;
      if (t == token::error)
        return fail_reader();
      if constexpr (Limit != no_limit)
        if (out.size() == Limit)
          return fail(error::too_long);
      if constexpr (growing_list<M>) {
        if constexpr (std::same_as<typename M::value_type, bool>) { // packed: no reference to one
          bool element = false;
          if (!value(element))
            return false;
          out.push_back(element);
        } else {
          out.emplace_back();
          if (!value(out.back()))
            return false;
        }
      } else {
        if (out.full())
          return fail(error::too_long);
        out.resize(out.size() + 1);
        if (!value(out[out.size() - 1]))
          return false;
      }
    }
  }
  template <std::size_t Limit, class E>
  bool array_in_store(std::span<const E>& out) noexcept(quiet) {
    out = {};
    E* elements = nullptr;
    const std::size_t room = elements_ahead<Limit, E>();
    std::size_t size = 0;
    for (;;) {
      const token t = r_.next();
      if (t == token::end_array) {
        out = std::span<const E>(elements, size);
        return true;
      }
      if (t == token::error)
        return fail_reader();
      if (size == Limit)
        return fail(error::too_long);
      if (elements == nullptr) {
        if (room <= ~std::size_t{0} / sizeof(E))
          elements = static_cast<E*>(store_.allocate(room * sizeof(E), alignof(E)));
        if (elements == nullptr)
          return fail(error::overflow);
      }
      VTR_ASSERT(size < room); // count_elements and shortest_text say so
      E* const at = ::new (static_cast<void*>(elements + size)) E{};
      if (!value(*at))
        return false;
      ++size;
    }
  }

  // An object of any names after its `{`.
  template <std::size_t Limit, class M>
  bool map(M& out) {
    out.clear();
    for (;;) {
      const token t = r_.next();
      if (t == token::end_object)
        return true;
      if (t == token::error)
        return fail_reader();
      if constexpr (Limit != no_limit)
        if (out.size() == Limit)
          return fail(error::too_long);
      typename M::key_type name = key_for(out);
      (void)text(name);
      const auto [at, added] = out.try_emplace(static_cast<typename M::key_type&&>(name));
      if (!added)
        return fail(error::duplicate_member);
      (void)r_.next();
      if (!value(at->second))
        return false;
    }
  }
  // An empty name with the map's own memory, so that moving it in takes no second piece.
  template <class M>
  static typename M::key_type key_for(const M& map) {
    if constexpr (requires { typename M::key_type(map.get_allocator()); })
      return typename M::key_type(map.get_allocator());
    else
      return typename M::key_type{};
  }

  // An object after its `{`: members by name, then the required ones checked present and
  // the absent optional ones emptied.
  template <class M>
  bool object(M& out) noexcept(quiet) {
    static constexpr auto desc = description_of<M>();
    using index = std::make_index_sequence<detail::member_count<M>>;
    bool seen[detail::member_count<M> == 0 ? 1 : detail::member_count<M>]{};
    for (;;) {
      const token t = r_.next();
      if (t == token::end_object)
        break;
      if (t == token::error)
        return fail_reader();
      std::size_t at = detail::member_count<M>; // t is token::key
      [&]<std::size_t... I>(std::index_sequence<I...>) {
        (void)((raw_equals(r_.text(), std::get<I>(desc.items).name) ? (at = I, true) : false) ||
               ...);
      }(index{});
      if (at == detail::member_count<M>) {
        if constexpr (desc.refuses_unknown)
          return fail(error::unknown_member);
        if (r_.skip() == token::error)
          return fail_reader();
        continue;
      }
      if (seen[at])
        return fail(error::duplicate_member);
      seen[at] = true;
      (void)r_.next();
      bool ok = false;
      [&]<std::size_t... I>(std::index_sequence<I...>) {
        (void)((at == I ? (ok = value<std::get<I>(desc.items).limit>(
                               member_of(std::get<I>(desc.items), out)),
                           true)
                        : false) ||
               ...);
      }(index{});
      if (!ok)
        return false;
    }
    bool ok = true;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)(([&] {
        if (seen[I])
          return true;
        if constexpr (std::get<I>(desc.items).keeps_default)
          return true;
        auto& member = member_of(std::get<I>(desc.items), out);
        if constexpr (is_optional<std::remove_cvref_t<decltype(member)>>::value) {
          member.reset();
          return true;
        } else {
          missing_ = std::get<I>(desc.items).name;
          ok = fail(error::missing_member);
          return false;
        }
      }() && ...));
    }(index{});
    return ok;
  }

  // The refusal as a value: its pointer formatted into the store (the reader's path, and
  // for a missing member its name escaped as RFC 6901 3 says).
  failure_type failure() noexcept {
    failure_type out = refusal();
    if constexpr (requires { r_.path(); }) {
      const std::span<const path_element> path = r_.path();
      std::size_t bound = missing_.empty() ? 0 : 1 + 2 * missing_.size();
      for (const path_element& e : path) // "/" and an index's 20 digits, or a name's bytes
        bound += 1 + (e.is_index() ? 20 : 2 * e.key.size()); // each at most "~0" or "~1"
      if (bound == 0)
        return out;
      char* const at = static_cast<char*>(store_.allocate(bound, 1));
      const auto written =
          at == nullptr ? std::expected<std::string_view, error>(std::unexpected(error::overflow))
                        : format_pointer(path, std::span<char>(at, bound));
      if (!written.has_value()) {
        out.pointer_lost = true;
        return out;
      }
      std::size_t used = written->size();
      if (!missing_.empty()) {
        at[used++] = '/';
        for (const char c : missing_) {
          if (c == '~' || c == '/') {
            at[used++] = '~';
            at[used++] = c == '~' ? '0' : '1';
          } else {
            at[used++] = c;
          }
        }
      }
      out.pointer = std::string_view(at, used);
    } else {
      out.pointer_lost = true;
    }
    return out;
  }
  // The same without its pointer.
  failure_type refusal() noexcept {
    if constexpr (with_names)
      return {{code_, r_.offset(), {}, false}, names_};
    else
      return {code_, r_.offset(), {}, false};
  }

  Reader r_;
  Store& store_;
  error code_ = error::unexpected_end; // the first refusal; set by fail and fail_reader
  std::string_view missing_;           // the missing member's name, for its pointer
  // The names of the enumeration that a text was none of; set with `unknown_name`.
  [[no_unique_address]] std::conditional_t<with_names, std::string_view, no_names> names_;
};

} // namespace vtr::json::detail

namespace vtr::json {

template <readable T, string_store S>
read_result<T> read(std::string_view text, S& store) noexcept(reads_without_throw<T>) {
  return detail::binder<T, S>(text, store).run();
}

template <readable T, reader_options Options, string_store S>
read_result<T> read_next(basic_reader<Options>& in, S& store) noexcept(reads_without_throw<T>) {
  (void)in.next();
  return detail::binder<T, S, basic_reader<Options>&>(in, store).run_here();
}

} // namespace vtr::json
