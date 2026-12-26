#include <vtr/x509/pem.hpp>

#if __STDC_HOSTED__
#include <cstddef>
#include <optional>
#include <utility>

namespace vtr::x509 {

result<void> certificate_list::add(bytes der) {
  return add_at(parsed_.size() - until_.size(), der);
}

result<void> certificate_list::add(bytes der, der::seconds issued_until) {
  std::size_t before = 0; // how many dates come before this one
  while (before < until_.size() && until_[before] >= issued_until)
    ++before;
  if (until_.size() == until_.capacity())
    until_.reserve(2 * until_.size() + 4);
  if (auto added = add_at(parsed_.size() - until_.size() + before, der); !added)
    return added;
  until_.insert(until_.begin() + static_cast<std::ptrdiff_t>(before), issued_until);
  return {};
}

result<void> certificate_list::add_at(std::size_t place, bytes der) {
  std::vector<std::byte> own(der.begin(), der.end());
  auto cert = parse_trust_anchor(own);
  if (!cert)
    return std::unexpected(cert.error());
  // All the room first, so that a throw leaves the three equally long.
  if (owned_.size() == encoded_.capacity()) { // the last one that gets room
    const std::size_t room = 2 * owned_.size() + 4;
    owned_.reserve(room);
    parsed_.reserve(room);
    encoded_.reserve(room);
  }
  const auto at = static_cast<std::ptrdiff_t>(place);
  encoded_.insert(encoded_.begin() + at, bytes(own));
  parsed_.insert(parsed_.begin() + at, *cert);
  owned_.insert(owned_.begin() + at, std::move(own)); // the bytes stay where the views look
  return {};
}

namespace {

constexpr std::string_view begin_mark = "-----BEGIN ";
constexpr std::string_view begin_certificate = "-----BEGIN CERTIFICATE-----";
constexpr std::string_view end_certificate = "-----END CERTIFICATE-----";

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

// Base64 (RFC 4648 section 4), strict but for blanks.
class base64_reader {
public:
  bool line(std::string_view text) {
    for (const char c : text) {
      if (c == ' ' || c == '\t')
        continue;
      if (c == '=') {
        ++pads_;
        continue;
      }
      const int value = value_of(c);
      if (value < 0 || pads_ != 0)
        return false;
      held_ = (held_ << 6) | static_cast<unsigned>(value);
      bits_ += 6;
      if (bits_ >= 8) {
        bits_ -= 8;
        out_.push_back(static_cast<std::byte>(held_ >> bits_));
        held_ &= (1u << bits_) - 1;
      }
    }
    return true;
  }
  // 0, 4 or 2 bits are over, which take 0, 1 or 2 pads and are zero. 6 are half a byte.
  bool complete() const { return bits_ != 6 && pads_ * 2 == bits_ && held_ == 0; }
  bytes decoded() const { return out_; }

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
  std::vector<std::byte> out_;
  unsigned held_ = 0;
  unsigned bits_ = 0;
  std::size_t pads_ = 0;
};

// What a block is that stands where a certificate was meant; `line` begins it.
pem_refusal kind_of(std::string_view line, const line_reader& after) {
  if (line.contains("ENCRYPTED PRIVATE KEY") ||
      (line.contains("PRIVATE KEY") && after.rest_starts_with("Proc-Type: 4,ENCRYPTED")))
    return pem_refusal::locked_key;
  if (line.contains("PRIVATE KEY"))
    return pem_refusal::private_key;
  if (line.contains("CERTIFICATE REQUEST"))
    return pem_refusal::request;
  return pem_refusal::other_block;
}

bool is_key(pem_refusal r) { return r == pem_refusal::private_key || r == pem_refusal::locked_key; }

// A text that only looks like one, by its first bytes.
std::optional<pem_refusal> other_form(std::string_view text) {
  if (text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff"))
    return pem_refusal::utf16;
  // A SEQUENCE whose length takes more bytes, as every certificate's does.
  if (text.size() >= 2 && text[0] == '\x30' && (static_cast<unsigned char>(text[1]) & 0x80) != 0)
    return pem_refusal::binary;
  return std::nullopt;
}

class pem_reader {
public:
  pem_reader(std::string_view text, bool leave_out) : lines_(text), leave_out_(leave_out) {}

  std::expected<certificate_list, pem_error> run() {
    while (const auto line = lines_.next())
      if (!take(*line))
        return std::unexpected(refusal_);
    if (inside_ && !refuse(pem_refusal::cut_off, first_line_))
      return std::unexpected(refusal_);
    if (found_.certificates().empty() && !leave_out_)
      return std::unexpected(instead_);
    return std::move(found_);
  }

private:
  // False when the text is refused, for `refusal_`.
  bool take(std::string_view line) {
    if (!line.starts_with("-----")) {
      if (!inside_ || body_.line(line))
        return true;
      return refuse(pem_refusal::damaged, lines_.number());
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
    if (found_.certificates().size() == max_pem_certificates) {
      refusal_ = {pem_refusal::too_many, first_line_};
      return false;
    }
    if (const auto added = found_.add(body_.decoded()); !added) {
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
    found_.leave_one_out();
    inside_ = false;
    passing_ = true;
    return true;
  }

  line_reader lines_;
  const bool leave_out_;
  certificate_list found_;
  base64_reader body_;
  bool inside_ = false;  // a certificate's block
  bool passing_ = false; // the rest of one that is left out
  std::size_t first_line_ = 1;
  pem_error refusal_{};
  pem_error instead_{pem_refusal::no_certificate}; // the answer when no certificate is there
};

std::expected<certificate_list, pem_error> read(std::string_view text, bool leave_out) {
  if (text.size() > max_pem_text)
    return std::unexpected(pem_error{pem_refusal::too_large});
  if (const auto form = other_form(text))
    return std::unexpected(pem_error{*form});
  if (text.starts_with("\xef\xbb\xbf")) // what some editors put before UTF-8
    text.remove_prefix(3);
  return pem_reader(text, leave_out).run();
}

} // namespace

std::expected<certificate_list, pem_error> read_pem(std::string_view text) {
  return read(text, false);
}

std::expected<certificate_list, pem_error> read_pem_bundle(std::string_view text) {
  return read(text, true);
}

std::string_view describe(const pem_error& e) noexcept {
  switch (e.why) {
  case pem_refusal::no_certificate:
    return "there is no certificate here: one begins with a line -----BEGIN CERTIFICATE-----";
  case pem_refusal::binary:
    return "this is not text: a certificate in its binary form (DER) looks like this";
  case pem_refusal::utf16:
    return "this text is stored as UTF-16: save it again as UTF-8";
  case pem_refusal::private_key:
    return "this is a private key, and a certificate was wanted: keep the key to yourself";
  case pem_refusal::locked_key:
    return "this key is locked with a password: a certificate was wanted, which never is";
  case pem_refusal::request:
    return "this is the request for a certificate: the certificate is what came back for it";
  case pem_refusal::other_block:
    return "this block is something else: a certificate's says -----BEGIN CERTIFICATE-----";
  case pem_refusal::cut_off:
    return "a part of this certificate is missing: copy it from the line with BEGIN to the one "
           "with END";
  case pem_refusal::damaged:
    return "this certificate is damaged: fetch or copy it again";
  case pem_refusal::not_accepted:
    return "this certificate is of a kind that is not accepted here";
  case pem_refusal::too_large:
    return "this is more than 4 MiB of text";
  case pem_refusal::too_many:
    return "there are more than 1024 certificates here";
  }
  return "unknown";
}

} // namespace vtr::x509
#endif
