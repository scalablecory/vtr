// What a request of a web::client brings along (vtr/web/client.hpp): a text, or something that
// gives its bytes in pieces while they are sent, so that a film takes no more memory than a line.
//
//   co_await web.post(address, "4.5");
//   co_await web.post(address, web::file("garden.jpg"));   // vtr/web/file.hpp
//   co_await web.post(address, readings);                  // a class of the program's own
//
// A class of the program's own has one of
//
//   std::size_t read(std::span<std::byte> room);
//   task<std::size_t> read(std::span<std::byte> room);
//   task<std::size_t> read(std::span<std::byte> room, io::cancel_token stop);
//
// which writes the next bytes into `room`, never an empty one, and says how many; 0 is the end,
// or that `stop` came. A `read` that waits and knows no `stop` holds a request up that is to end.
// And if it can:
//
//   std::optional<std::uint64_t> size();   // all bytes there will be, empty when it cannot say
//   bool rewind();                         // the next read() begins anew; false: it cannot
//
// With a size the server hears it first, and no byte after that many is asked for; fewer throw
// web::error::body_too_short. Without one the body goes out in chunks (RFC 9112 7.1), which a few
// servers refuse. `rewind` comes first in each request, so that a source can be sent again; one
// without it goes on where it stands, and a redirect that wants the body once more (307, 308) is
// the answer that the program gets. What one of these throws ends the request and passes through;
// the server then knows that it has only a part.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::web {

namespace detail {
// The three forms of a source's `read`.
template <class Source>
concept reads_at_once = requires(Source& source, std::span<std::byte> room) {
  { source.read(room) } -> std::convertible_to<std::size_t>;
};
template <class Source>
concept reads_later = requires(Source& source, std::span<std::byte> room) {
  { source.read(room) } -> std::same_as<task<std::size_t>>;
};
template <class Source>
concept reads_until_told =
    requires(Source& source, std::span<std::byte> room, io::cancel_token stop) {
      { source.read(room, stop) } -> std::same_as<task<std::size_t>>;
    };
} // namespace detail

// Gives its bytes in pieces, as above. Its other two functions are optional.
template <class Source>
concept piece_source = detail::reads_at_once<Source> || detail::reads_later<Source> ||
                       detail::reads_until_told<Source>;

namespace detail {
// A text or a source, for web::client: it looks into what it is made from, which outlives it.
class body {
public:
  body() noexcept = default;
  explicit body(std::string_view text) noexcept : text_(text) {}
  template <piece_source Source>
  explicit body(Source& source) noexcept
      : source_(const_cast<void*>(static_cast<const void*>(__builtin_addressof(source)))),
        acts_(&acts_of<Source>::own) {}

  // Whether it comes in pieces; `text` is all of it if not.
  [[nodiscard]] bool in_pieces() const noexcept { return source_ != nullptr; }
  [[nodiscard]] std::string_view text() const noexcept { return text_; }
  [[nodiscard]] bool empty() const noexcept { return !in_pieces() && text_.empty(); }

  // Of a body in pieces: what its three functions do.
  task<std::size_t> read(std::span<std::byte> room, io::cancel_token stop) const {
    return acts_->read(source_, room, stop);
  }
  [[nodiscard]] std::optional<std::uint64_t> size() const { return acts_->size(source_); }
  [[nodiscard]] bool rewind() const { return acts_->rewind(source_); }

private:
  struct acts {
    task<std::size_t> (*read)(void*, std::span<std::byte>, io::cancel_token);
    std::optional<std::uint64_t> (*size)(void*);
    bool (*rewind)(void*);
  };
  template <class Source>
  struct acts_of {
    static task<std::size_t> read(void* from, std::span<std::byte> room, io::cancel_token stop) {
      auto& source = *static_cast<Source*>(from);
      if constexpr (detail::reads_until_told<Source>)
        co_return co_await source.read(room, stop);
      else if constexpr (detail::reads_later<Source>)
        co_return co_await source.read(room);
      else
        co_return source.read(room);
    }
    static std::optional<std::uint64_t> size(void* from) {
      if constexpr (requires(Source& source) { source.size(); })
        return static_cast<Source*>(from)->size();
      else
        return std::nullopt;
    }
    static bool rewind(void* from) {
      if constexpr (requires(Source& source) { source.rewind(); })
        return static_cast<Source*>(from)->rewind();
      else
        return false;
    }
    static constexpr acts own{&read, &size, &rewind};
  };

  std::string_view text_;
  void* source_ = nullptr; // `acts_` knows its type, and whether it is const
  const acts* acts_ = nullptr;
};
} // namespace detail

} // namespace vtr::web
