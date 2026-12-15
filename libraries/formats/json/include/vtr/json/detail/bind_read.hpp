// `json::read`'s walk (bind.hpp): a reader with a path, driven along a type's description.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/json/bind.hpp>

namespace vtr::json::detail {

// One read: the reader, the store for decoded strings, and the first refusal.
template <class T, class Store>
class binder {
public:
  using reader_type =
      basic_reader<reader_options{.max_depth = depth_of<T>() + extra_depth, .track_path = true}>;

  // `text` and `store` must outlive the binder and what it reads.
  binder(std::string_view text, Store& store) noexcept : r_(text), store_(store) {}

  read_result<T> run() noexcept {
    T out{};
    (void)r_.next();
    if (value(out)) {
      if (r_.next() == token::end)
        return out;
      fail_reader(); // only an error follows a whole value, never another token
    }
    return std::unexpected(failure());
  }

private:
  bool fail(error code) noexcept {
    code_ = code;
    return false;
  }
  bool fail_reader() noexcept {
    code_ = *r_.failure();
    return false;
  }

  // Reads the value whose first token is the reader's current one into `out`.
  template <class M>
  bool value(M& out) noexcept {
    const token t = r_.current();
    if (t == token::error)
      return fail_reader();
    if constexpr (is_optional<M>::value) {
      if (t == token::null) {
        out.reset();
        return true;
      }
      if (!out.has_value())
        out.emplace();
      return value(*out);
    } else if constexpr (std::same_as<M, bool>) {
      if (t != token::literal_true && t != token::literal_false)
        return fail(error::wrong_type);
      out = t == token::literal_true;
      return true;
    } else if constexpr (integer_member<M> || std::same_as<M, double>) {
      if (t != token::number)
        return fail(error::wrong_type);
      std::expected<M, error> n{};
      if constexpr (std::same_as<M, double>)
        n = to_double(r_.text());
      else
        n = to_integer<M>(r_.text());
      if (!n.has_value())
        return fail(n.error());
      out = *n;
      return true;
    } else if constexpr (std::same_as<M, std::string_view>) {
      if (t != token::string)
        return fail(error::wrong_type);
      return text(out);
    } else if constexpr (is_text<M>) {
      if (t != token::string)
        return fail(error::wrong_type);
      const auto decoded = unescape(r_.text(), out.storage());
      if (!decoded.has_value()) // the reader checked the escapes: only the room is left
        return fail(error::too_long);
      out.resize(decoded->size(), true);
      return true;
    } else if constexpr (is_bounded<M>::value) {
      if (t != token::begin_array)
        return fail(error::wrong_type);
      return array(out);
    } else {
      if (t != token::begin_object)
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

  // An array after its `[`: each element into the next slot, refused past the capacity.
  template <class M>
  bool array(M& out) noexcept {
    out.clear();
    for (;;) {
      const token t = r_.next();
      if (t == token::end_array)
        return true;
      if (t == token::error)
        return fail_reader();
      if (out.full())
        return fail(error::too_long);
      out.resize(out.size() + 1);
      if (!value(out[out.size() - 1]))
        return false;
    }
  }

  // An object after its `{`: members by name, then the required ones checked present and
  // the absent optional ones emptied.
  template <class M>
  bool object(M& out) noexcept {
    static constexpr auto d = description_of<M>();
    constexpr std::size_t count = d.size;
    using index = std::make_index_sequence<count>;
    bool seen[count == 0 ? 1 : count]{};
    for (;;) {
      const token t = r_.next();
      if (t == token::end_object)
        break;
      if (t == token::error)
        return fail_reader();
      std::size_t at = count; // t is token::key
      [&]<std::size_t... I>(std::index_sequence<I...>) {
        (void)((raw_equals(r_.text(), std::get<I>(d.items).name) ? (at = I, true) : false) ||
               ...);
      }(index{});
      if (at == count) {
        if constexpr (d.refuses_unknown)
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
        (void)((at == I ? (ok = value(out.*(std::get<I>(d.items).member)), true) : false) || ...);
      }(index{});
      if (!ok)
        return false;
    }
    bool ok = true;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)(([&] {
               if (seen[I])
                 return true;
               auto& member = out.*(std::get<I>(d.items).member);
               if constexpr (is_optional<std::remove_cvref_t<decltype(member)>>::value) {
                 member.reset();
                 return true;
               } else {
                 missing_ = std::get<I>(d.items).name;
                 ok = fail(error::missing_member);
                 return false;
               }
             }() &&
             ...));
    }(index{});
    return ok;
  }

  // The refusal as a value: its pointer formatted into the store (the reader's path, and
  // for a missing member its name escaped as RFC 6901 3 says).
  read_failure failure() noexcept {
    read_failure f{code_, r_.offset(), {}, false};
    const std::span<const path_element> path = r_.path();
    std::size_t bound = missing_.empty() ? 0 : 1 + 2 * missing_.size();
    for (const path_element& e : path) // "/" and an index's 20 digits, or a name's bytes
      bound += 1 + (e.is_index() ? 20 : 2 * e.key.size()); // each at most "~0" or "~1"
    if (bound == 0)
      return f;
    char* const at = static_cast<char*>(store_.allocate(bound, 1));
    const auto written =
        at == nullptr ? std::expected<std::string_view, error>(std::unexpected(error::overflow))
                      : format_pointer(path, std::span<char>(at, bound));
    if (!written.has_value()) {
      f.pointer_lost = true;
      return f;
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
    f.pointer = std::string_view(at, used);
    return f;
  }

  reader_type r_;
  Store& store_;
  error code_ = error::unexpected_end; // the first refusal; set by fail and fail_reader
  std::string_view missing_;           // the missing member's name, for its pointer
};

} // namespace vtr::json::detail

namespace vtr::json {

template <readable T, string_store S>
read_result<T> read(std::string_view text, S& store) noexcept {
  return detail::binder<T, S>(text, store).run();
}

} // namespace vtr::json
