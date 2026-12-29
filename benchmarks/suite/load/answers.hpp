// Reads the answers of one HTTP/1.1 connection from the bytes that come, whatever pieces they
// come in, and says of each whether it is the right one: the status, the length and every byte of
// the content of the answer that the server gave before the run.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>

namespace load {

// What every answer has to be.
struct right_answer {
  std::uint16_t status = 200;
  std::string content;
  // False for a page that is another one each time: then only the status counts.
  bool same_content = true;
};

enum class verdict : std::uint8_t {
  right,
  wrong_status,  // another status than the right one
  wrong_content, // its status, and another length
  changed,       // its status and length, and other bytes
};

// One connection's reader. `right` outlives it. Its buffer has room for a whole head:
// head_room bytes.
class answer_reader {
public:
  static constexpr std::size_t head_room = 16 * 1024;

  // With `kept`, which outlives it too, the content of every answer is added there.
  explicit answer_reader(const right_answer& right, std::string* kept = nullptr) noexcept
      : right_(&right), kept_(kept) {}

  // Takes the bytes that have come, those first that an earlier call left, and calls
  // `ended(verdict)` after each whole answer. Returns how many it used up: the caller gives the
  // others again, with more behind them. Bytes that are no HTTP/1.1 answer: broken() from then on.
  // The bytes are changed.
  template <class Ended>
  std::size_t feed(std::span<char> bytes, Ended&& ended) {
    const std::size_t all = bytes.size();
    while (!bytes.empty() && !broken_) {
      const std::size_t used = in_content_ ? content(bytes) : head(bytes);
      bytes = bytes.subspan(used);
      if (whole_) {
        whole_ = false;
        in_content_ = false;
        ended(judge());
      } else if (used == 0) {
        break;
      }
    }
    return all - bytes.size();
  }

  // The connection ended. True, with its verdict in `out`, when that was the end of an answer
  // whose length nobody had said.
  bool ended_by_close(verdict& out) noexcept {
    if (!in_content_ || framing_ != vtr::http::response_framing::until_close)
      return false;
    in_content_ = false;
    out = judge();
    return true;
  }

  // In the middle of an answer, as far as the bytes fed tell. The caller knows of those that feed
  // left.
  [[nodiscard]] bool in_content() const noexcept { return in_content_; }
  [[nodiscard]] bool broken() const noexcept { return broken_; }
  // The last answer whose head has come said that the connection ends with it.
  [[nodiscard]] bool said_close() const noexcept { return said_close_; }
  // Of the last answer.
  [[nodiscard]] std::uint16_t status() const noexcept { return status_; }

private:
  static constexpr vtr::http::limits limits{.max_head = head_room,
                                            .max_body = std::numeric_limits<std::uint64_t>::max()};

  std::size_t head(std::span<char> bytes) noexcept {
    // The head's fields, 32 bytes for each. A head with more than fit is refused as broken.
    alignas(16) std::array<std::byte, 4096> room;
    vtr::alloc::arena entries{std::span<std::byte>(room)};
    vtr::http::response_head head;
    const auto state = parser_.feed(bytes, limits, false, head, entries);
    if (state == vtr::http::head_state::failed)
      broken_ = true;
    if (state != vtr::http::head_state::complete)
      return 0;
    const std::size_t size = parser_.head_size();
    parser_.reset();
    if (head.interim()) // 100 Continue and its like: the answer is still to come
      return size;
    status_ = head.status;
    said_close_ = !head.keep_alive;
    framing_ = head.body;
    left_ = head.content_length;
    at_ = 0;
    length_ = 0;
    same_ = true;
    chunks_ = {};
    if (framing_ == vtr::http::response_framing::none ||
        (framing_ == vtr::http::response_framing::length && left_ == 0))
      whole_ = true;
    else
      in_content_ = true;
    return size;
  }

  std::size_t content(std::span<char> bytes) noexcept {
    switch (framing_) {
    case vtr::http::response_framing::chunked: {
      const auto part = chunks_.feed(bytes, limits);
      broken_ = part.failed;
      compare(bytes.first(part.produced));
      whole_ = part.done;
      return part.consumed;
    }
    case vtr::http::response_framing::length: {
      const auto part = static_cast<std::size_t>(std::min<std::uint64_t>(left_, bytes.size()));
      compare(bytes.first(part));
      left_ -= part;
      whole_ = left_ == 0;
      return part;
    }
    default:
      compare(bytes);
      return bytes.size();
    }
  }

  void compare(std::span<const char> part) noexcept {
    if (kept_ != nullptr)
      kept_->append(part.data(), part.size());
    const std::string& right = right_->content;
    length_ += part.size();
    if (!right_->same_content || part.empty())
      return;
    if (!same_ || part.size() > right.size() - at_ ||
        std::memcmp(part.data(), right.data() + at_, part.size()) != 0)
      same_ = false;
    else
      at_ += part.size();
  }
  [[nodiscard]] verdict judge() const noexcept {
    if (status_ != right_->status)
      return verdict::wrong_status;
    if (!right_->same_content)
      return verdict::right;
    if (length_ != right_->content.size())
      return verdict::wrong_content;
    return same_ ? verdict::right : verdict::changed;
  }

  const right_answer* right_;
  std::string* kept_;
  vtr::http::response_parser parser_;
  vtr::http::chunked_decoder chunks_;
  std::uint64_t left_ = 0;   // bytes of the content still to come, when the head gave its length
  std::uint64_t length_ = 0; // bytes of the content so far
  std::size_t at_ = 0;       // of them, those that were as they should be
  std::uint16_t status_ = 0;
  vtr::http::response_framing framing_ = vtr::http::response_framing::none;
  bool same_ = true; // all bytes of the content so far were as they should be
  bool in_content_ = false;
  bool whole_ = false; // the answer has just ended; feed() tells and clears it
  bool said_close_ = false;
  bool broken_ = false;
};

} // namespace load
