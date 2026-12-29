#include <vtr/x509/detail/pem_text.hpp>
#include <vtr/x509/pem_chain.hpp>

namespace vtr::x509 {

namespace {

// What pem_reader fills: the caller's room.
class in_room {
public:
  static constexpr pem_refusal no_room = pem_refusal::no_chain_room;
  in_room(std::span<std::byte> room, std::span<bytes> chain) : room_(room), chain_(chain) {}

  void begin() { end_ = start_; }
  bool put(std::byte b) {
    if (end_ == room_.size())
      return false;
    room_[end_++] = b;
    return true;
  }
  result<void> add() {
    const bytes der = bytes(room_).subspan(start_, end_ - start_);
    if (const auto read = parse_trust_anchor(der); !read)
      return std::unexpected(read.error());
    chain_[count_++] = der;
    start_ = end_;
    return {};
  }
  bool empty() const { return count_ == 0; }
  bool full() const { return count_ == chain_.size(); }
  void leave_one_out() {}
  std::size_t count() const { return count_; }

private:
  std::span<std::byte> room_;
  std::span<bytes> chain_;
  std::size_t start_ = 0, end_ = 0; // of the certificate at hand
  std::size_t count_ = 0;
};

} // namespace

std::expected<std::size_t, pem_error>
read_pem_chain(std::string_view text, std::span<std::byte> room, std::span<bytes> chain) noexcept {
  if (const auto form = detail::other_form(text))
    return std::unexpected(pem_error{*form});
  in_room found(room, chain);
  detail::pem_reader reader(detail::without_mark(text), found, false);
  if (const auto read = reader.run(); !read)
    return std::unexpected(read.error());
  return found.count();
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
  case pem_refusal::no_chain_room:
    return "these are more certificates than a server shows: its own, and then the few that it "
           "was signed by, are enough";
  }
  return "unknown";
}

} // namespace vtr::x509
