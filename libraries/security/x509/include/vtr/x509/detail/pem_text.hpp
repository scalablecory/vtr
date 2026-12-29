// The text of PEM (RFC 7468): lines, base64, and the reader of a text's certificates, over
// whatever keeps them (pem.cpp has a list on the heap, pem_chain.cpp a caller's room). A
// private key's text is read by the same lines and base64 (private_key.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/x509/error.hpp>
#include <vtr/x509/pem_error.hpp>

namespace vtr::x509::detail {

inline constexpr std::string_view begin_mark = "-----BEGIN ";
inline constexpr std::string_view begin_certificate = "-----BEGIN CERTIFICATE-----";
inline constexpr std::string_view end_certificate = "-----END CERTIFICATE-----";

class line_reader {
public:
  explicit line_reader(std::string_view text) : rest_(text) {}
  // The next line without what ends it and without blanks around it. Nothing at the end.
  std::optional<std::string_view> next() {
    if (rest_.empty())
      return std::nullopt;
    ++number_;
    const std::size_t end = rest_.find_first_of("\r\n");
    std::string_view line = rest_.substr(0, end);
    if (end == std::string_view::npos)
      rest_ = {};
    else
      rest_.remove_prefix(end + (rest_.substr(end).starts_with("\r\n") ? 2 : 1));
    const std::size_t first = line.find_first_not_of(" \t");
    if (first == std::string_view::npos)
      return std::string_view{};
    return line.substr(first, line.find_last_not_of(" \t") - first + 1);
  }
  std::size_t number() const { return number_; } // of the line that `next` returned
  bool rest_starts_with(std::string_view text) const { return rest_.starts_with(text); }

private:
  std::string_view rest_;
  std::size_t number_ = 0;
};

// Base64 (RFC 4648 section 4), strict but for blanks. `put` takes each byte, and says whether
// there was room for it.
class base64_reader {
public:
  enum class taken : std::uint8_t { all, no_base64, no_room };
  template <class Put>
  taken line(std::string_view text, Put&& put) {
    for (const char c : text) {
      if (c == ' ' || c == '\t')
        continue;
      if (c == '=') {
        ++pads_;
        continue;
      }
      const int value = value_of(c);
      if (value < 0 || pads_ != 0)
        return taken::no_base64;
      held_ = (held_ << 6) | static_cast<unsigned>(value);
      bits_ += 6;
      if (bits_ >= 8) {
        bits_ -= 8;
        if (!put(static_cast<std::byte>(held_ >> bits_)))
          return taken::no_room;
        held_ &= (1u << bits_) - 1;
      }
    }
    return taken::all;
  }
  // 0, 4 or 2 bits are over, which take 0, 1 or 2 pads and are zero. 6 are half a byte.
  bool complete() const { return bits_ != 6 && pads_ * 2 == bits_ && held_ == 0; }

private:
  static int value_of(char c) {
    if (c >= 'A' && c <= 'Z')
      return c - 'A';
    if (c >= 'a' && c <= 'z')
      return c - 'a' + 26;
    if (c >= '0' && c <= '9')
      return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
  }
  unsigned held_ = 0;
  unsigned bits_ = 0;
  std::size_t pads_ = 0;
};

// What a block is that stands where a certificate was meant; `line` begins it.
inline pem_refusal kind_of(std::string_view line, const line_reader& after) {
  if (line.contains("ENCRYPTED PRIVATE KEY") ||
      (line.contains("PRIVATE KEY") && after.rest_starts_with("Proc-Type: 4,ENCRYPTED")))
    return pem_refusal::locked_key;
  if (line.contains("PRIVATE KEY"))
    return pem_refusal::private_key;
  if (line.contains("CERTIFICATE REQUEST"))
    return pem_refusal::request;
  return pem_refusal::other_block;
}

inline bool is_key(pem_refusal r) {
  return r == pem_refusal::private_key || r == pem_refusal::locked_key;
}

// A text that only looks like one, by its first bytes.
inline std::optional<pem_refusal> other_form(std::string_view text) {
  if (text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff"))
    return pem_refusal::utf16;
  // A SEQUENCE whose length takes more bytes, as every certificate's does.
  if (text.size() >= 2 && text[0] == '\x30' && (static_cast<unsigned char>(text[1]) & 0x80) != 0)
    return pem_refusal::binary;
  return std::nullopt;
}

// What some editors put before UTF-8.
inline std::string_view without_mark(std::string_view text) {
  return text.starts_with("\xef\xbb\xbf") ? text.substr(3) : text;
}

// Reads the certificates of a text into a `Found`:
//   - begin(): a certificate begins; put(byte): its next byte, false without room for it;
//   - add(): it is whole; an error when it is none that is read here;
//   - empty(); full(): whether one more is one too many;
//   - no_room: the refusal when put() or full() says so;
//   - leave_one_out(): counts one, where the reader leaves out what it cannot read.
template <class Found>
class pem_reader {
public:
  // `found` outlives it.
  pem_reader(std::string_view text, Found& found, bool leave_out)
      : lines_(text), found_(&found), leave_out_(leave_out) {}

  std::expected<void, pem_error> run() {
    while (const auto line = lines_.next())
      if (!take(*line))
        return std::unexpected(refusal_);
    if (inside_ && !refuse(pem_refusal::cut_off, first_line_))
      return std::unexpected(refusal_);
    if (found_->empty() && !leave_out_)
      return std::unexpected(instead_);
    return {};
  }

private:
  // False when the text is refused, for `refusal_`.
  bool take(std::string_view line) {
    if (!line.starts_with("-----")) {
      if (!inside_)
        return true;
      switch (body_.line(line, [this](std::byte b) { return found_->put(b); })) {
      case base64_reader::taken::all:
        return true;
      case base64_reader::taken::no_base64:
        return refuse(pem_refusal::damaged, lines_.number());
      case base64_reader::taken::no_room:
        break;
      }
      return refuse(Found::no_room, first_line_);
    }
    if (line == end_certificate)
      return end();
    if (!line.starts_with(begin_mark)) // the end of something else, or a damaged one of this
      return !inside_ || refuse(pem_refusal::damaged, lines_.number());
    if (inside_ && !refuse(pem_refusal::cut_off, first_line_))
      return false;
    passing_ = false;
    first_line_ = lines_.number();
    if (line == begin_certificate) {
      inside_ = true;
      body_ = {};
      found_->begin();
      return true;
    }
    // The right word and not the right dashes, or everything in one line.
    if (line.starts_with(begin_certificate.substr(0, begin_certificate.size() - 4)) ||
        line == begin_certificate.substr(0, begin_certificate.size() - 5))
      return refuse(pem_refusal::damaged, first_line_);
    if (const auto kind = kind_of(line, lines_);
        is_key(kind) > is_key(instead_.why) || instead_.why == pem_refusal::no_certificate)
      instead_ = {kind, first_line_};
    return true;
  }

  bool end() {
    if (std::exchange(passing_, false)) // of one that is refused already
      return true;
    if (!inside_)
      return refuse(pem_refusal::cut_off, lines_.number());
    if (!body_.complete())
      return refuse(pem_refusal::damaged, first_line_) && close();
    if (found_->full()) {
      refusal_ = {Found::no_room, first_line_};
      return false;
    }
    if (const auto added = found_->add(); !added) {
      // The errors of the encoding are the ones that TLS calls decode_error.
      const bool no_der = to_alert(added.error()) == alert::decode_error;
      return refuse(no_der ? pem_refusal::damaged : pem_refusal::not_accepted, first_line_,
                    added.error()) &&
             close();
    }
    return close();
  }

  bool close() {
    inside_ = passing_ = false;
    return true;
  }

  // Leaves the block at hand out and goes on after its end, or refuses the text.
  bool refuse(pem_refusal why, std::size_t line, error cause = {}) {
    refusal_ = {why, line, cause};
    if (!leave_out_)
      return false;
    found_->leave_one_out();
    inside_ = false;
    passing_ = true;
    return true;
  }

  line_reader lines_;
  Found* found_;
  const bool leave_out_;
  base64_reader body_;
  bool inside_ = false;  // a certificate's block
  bool passing_ = false; // the rest of one that is left out
  std::size_t first_line_ = 1;
  pem_error refusal_{};
  pem_error instead_{pem_refusal::no_certificate}; // the answer when no certificate is there
};

} // namespace vtr::x509::detail
