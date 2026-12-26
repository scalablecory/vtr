// What a web server answered (vtr/web/client.hpp): its status and fields at once, its body when
// the program asks for it.
//
//   auto page = co_await web.get(url);
//   if (page.ok())
//     std::println("{}", co_await page.text());
//
// or a body larger than memory, in pieces:
//
//   while (const auto piece = co_await page.read()) // good until the next read
//     co_await file.write(*piece);
//
// Memory: a page for the head and a buffer of 16 KiB while the body comes; `text` keeps the
// text. An answer that goes before its end closes its connection.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::web {

namespace detail {
class open_answer;
} // namespace detail

// An answer, whose client outlives it. One `read` or `text` at a time. An object that was moved
// from can only be destroyed or assigned to.
class answer {
public:
  using lives_on_network = void; // its body comes over a connection: net::needs_network
  // For web::client, which has the head.
  explicit answer(detail::open_answer* made) noexcept : open_(made) {}
  answer(answer&& other) noexcept : open_(std::exchange(other.open_, nullptr)) {}
  answer& operator=(answer&& other) noexcept;
  ~answer();

  // The number that says how it went, as 200 or 404.
  [[nodiscard]] int status() const noexcept;
  // Whether that is a yes: 200 to 299.
  [[nodiscard]] bool ok() const noexcept { return status() >= 200 && status() <= 299; }
  // The number with the server's words, for a person: "404 Not Found".
  [[nodiscard]] std::string_view reason() const noexcept;
  // The first field of that name, however it is written; empty when there is none.
  [[nodiscard]] std::optional<std::string_view> field(std::string_view name) const noexcept;
  // All of them in their order: some, as Set-Cookie, come more than once.
  [[nodiscard]] std::span<const http::field> fields() const noexcept;
  // Where it comes from, after the redirects.
  [[nodiscard]] std::string_view address() const noexcept;

  // The next piece of the body, good until the next call; empty at its end. When none has come
  // within the request's `silence`, 30 seconds unless told, that is timed_out, whatever else the
  // server sent. With a token it is also empty when that came first: then `finished()` is false.
  // Throws web::error: connection_failure (cut_off, timed_out), protocol_failure (not_http),
  // out_of_space (no_memory); out_of_space (errc::no_space) without memory to start the call.
  task<std::optional<std::span<const std::byte>>> read(io::cancel_token stop = {}) &;
  void read(io::cancel_token stop = {}) && = delete; // the piece would outlive its answer
  // Whether the body was read to its end.
  [[nodiscard]] bool finished() const noexcept;

  // What is left of the body, all in one text that is good as long as the answer; a second call
  // gives the same one. It may take as long as the request itself (`within`). Its bytes are as
  // the server sent them: nothing says that they are UTF-8.
  // Throws: as read; out_of_space (too_long) when it is over `limit` bytes.
  static constexpr std::size_t usual_limit = std::size_t{1} << 20;
  task<std::string_view> text(std::size_t limit = usual_limit) &;
  // Empty when `stop` came first.
  task<std::optional<std::string_view>> text(std::size_t limit, io::cancel_token stop) &;
  void text(std::size_t limit = usual_limit) && = delete; // it would outlive its answer
  void text(std::size_t limit, io::cancel_token stop) && = delete;

private:
  detail::open_answer* open_;
};

} // namespace vtr::web
