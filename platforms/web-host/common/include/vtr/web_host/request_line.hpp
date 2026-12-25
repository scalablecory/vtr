// The event log's request line fitted to the console: a line is the record's prefix (the
// UTC time `HH:MM:SS.mmm`, the level's letter and the category, `prefix_columns`) and the
// message, and a console line is `console_columns` wide (the display's text grid at
// 800x480, and a terminal's 100), so a request line's fields share `message_columns`. The
// peer's address, the version, the status and the operation's mark, id and elapsed time
// (decision 0244) are as long as they are; a peer's
// method over `method_columns`, then its target, is shortened to fit, its longest prefix
// that fits followed by "...". A width is the escaped text's (vtr/log/text.hpp: a byte the
// log escapes takes four columns, a UTF-8 character one), and a shortened text also fits
// the record's text area (log::text_capacity, shared by the line's text fields), so the
// record never cuts it again. event_log.hpp's host_events writes the line, its end through
// request_end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/log/message.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/text.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

inline constexpr std::size_t console_columns = 100;
inline constexpr std::size_t prefix_columns = 20; // "12:04:31.207 I http "
inline constexpr std::size_t message_columns = console_columns - prefix_columns;
inline constexpr std::size_t method_columns = 16; // the longest standard method is 7
inline constexpr std::string_view cut_mark = "...";

// Counts the columns of what is written to it: one per byte that does not continue a
// UTF-8 sequence.
struct column_count {
  std::size_t columns = 0;
  void write(std::string_view piece) noexcept {
    for (const char c : piece)
      columns += (static_cast<unsigned char>(c) & 0xc0) != 0x80 ? 1 : 0;
  }
};

// The columns `text` takes once the log has escaped it.
[[nodiscard]] inline std::size_t escaped_columns(std::string_view text) noexcept {
  column_count count;
  log::write_escaped(count, text);
  return count.columns;
}

// The columns of `peer` as the line shows it: a mapped IPv4 address as IPv4.
[[nodiscard]] inline std::size_t peer_columns(const io::ipv6_address& peer) noexcept {
  char text[46];
  return peer.is_v4_mapped() ? io::format(peer.v4(), text) : io::format(peer, text);
}

// A text as it fits `columns` columns and `bytes` bytes: the text itself, or its longest
// prefix that ends on a UTF-8 character and fits with cut_mark after it, copied with the
// mark into this object. view() refers to this object or to the text.
class fitted_text {
public:
  fitted_text(std::string_view text, std::size_t columns, std::size_t bytes) noexcept {
    if (text.size() <= bytes && escaped_columns(text) <= columns) {
      view_ = text;
      return;
    }
    std::size_t keep = 0; // the longest prefix found to fit
    if (columns >= cut_mark.size() && bytes >= cut_mark.size()) {
      const std::size_t most = bytes - cut_mark.size();
      for (std::size_t n = 1; n <= text.size() && n <= most; ++n) {
        if (n < text.size() && (static_cast<unsigned char>(text[n]) & 0xc0) == 0x80)
          continue; // text[n] continues a character: not a place to cut
        if (escaped_columns(text.substr(0, n)) + cut_mark.size() > columns)
          break;
        keep = n;
      }
    }
    std::size_t at = 0;
    for (std::size_t i = 0; i < keep; ++i)
      buf_[at++] = text[i];
    for (const char c : cut_mark)
      if (at < sizeof buf_)
        buf_[at++] = c;
    view_ = {buf_, at};
  }
  fitted_text(const fitted_text&) = delete;
  fitted_text& operator=(const fitted_text&) = delete;

  [[nodiscard]] std::string_view view() const noexcept { return view_; }
  [[nodiscard]] std::size_t columns() const noexcept { return escaped_columns(view_); }

private:
  char buf_[log::text_capacity];
  std::string_view view_;
};

inline constexpr std::size_t request_status_columns = 3; // "200"
inline constexpr std::size_t request_threw_columns = 10; // "threw: 500"
// An operation line's mark, id and an end's elapsed time: "< #12345 (999 ms) ".
inline constexpr std::size_t operation_columns = 18;

// A request's fields fitted to the console, given to `emit(peer, method, target, version)`
// (the peer an io::ipv4_address when mapped, else the io::ipv6_address): what follows the
// version is `outcome_columns` wide (the status, "threw: 500", or nothing), and the
// operation's mark, id and elapsed time take operation_columns; the method and then the
// target are shortened when the line would not fit message_columns. A start fits as its done
// end would (request_status_columns), so both show the same target. The three texts emitted
// fit log::text_capacity together.
template <class Emit>
void fitted_request(std::string_view method_text, std::string_view target_text,
                    std::string_view version, const io::ipv6_address& peer,
                    std::size_t outcome_columns, const Emit& emit) noexcept {
  if (outcome_columns == 0)
    outcome_columns = request_status_columns;
  const std::size_t fixed = peer_columns(peer) + version.size() + outcome_columns +
                            operation_columns + 4; // four spaces between five fields
  const fitted_text method(method_text, method_columns, log::text_capacity - version.size());
  const std::size_t used = fixed + method.columns();
  const fitted_text target(target_text, used < message_columns ? message_columns - used : 0,
                           log::text_capacity - version.size() - method.view().size());
  if (peer.is_v4_mapped())
    emit(peer.v4(), method.view(), target.view(), version);
  else
    emit(peer, method.view(), target.view(), version);
}

inline constexpr log::message_text request_text{"{peer} {method} {target} {version} {status}"};
// A request's end (event_log.hpp's comment above host_events::request_started), `op` its
// operation: `who` the peer as the line shows it.
template <class Op, class Who>
void request_end(Op& op, const Who& who, std::string_view method, std::string_view target,
                 std::string_view version, std::uint16_t status) noexcept {
  if (status >= 500)
    op.template failed<log::level::warning, request_text>(who, method, target, version, status);
  else if (status >= 400)
    op.template done<log::level::notice, request_text>(who, method, target, version, status);
  else
    op.template done<request_text>(who, method, target, version, status);
}

} // namespace vtr::web_host
