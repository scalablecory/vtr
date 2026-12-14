// The record layer: RFC 8448's records (every protected one opened with the trace's keys
// and sealed again byte for byte, every plaintext one framed and written again), round
// trips with each suite, and every refusal with its alert.
#include "vectors.hpp"
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/record.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using aes128 = aes_128_gcm_sha256;

template <class S>
std::array<std::byte, S::hash::digest_size> test_secret(std::uint8_t seed) {
  std::array<std::byte, S::hash::digest_size> s;
  for (std::size_t i = 0; i < s.size(); ++i)
    s[i] = static_cast<std::byte>(seed + i);
  return s;
}

std::vector<std::byte> bytes_of(std::string_view s) {
  const auto b = std::as_bytes(std::span(s.data(), s.size()));
  return {b.begin(), b.end()};
}

// Seals `inner` (a TLSInnerPlaintext built by hand) as a record, bypassing seal's checks:
// for the receive-side refusals of contents a correct sender never produces.
template <class S>
std::vector<std::byte> seal_raw(std::span<const std::byte, S::hash::digest_size> secret_in,
                                std::uint64_t seq, std::span<const std::byte> inner) {
  auto k = derive_traffic_keys<typename S::hash, S::aead::key_size>(secret_in);
  const auto a = S::make(k.key.view(), {});
  std::byte nonce[12];
  std::memcpy(nonce, k.iv.view().data(), 12);
  for (int i = 0; i < 8; ++i)
    nonce[4 + i] ^= static_cast<std::byte>(seq >> (56 - 8 * i));
  const std::size_t len = inner.size() + 16;
  std::vector<std::byte> rec(5 + len);
  rec[0] = std::byte{23};
  rec[1] = rec[2] = std::byte{3};
  rec[3] = static_cast<std::byte>(len >> 8);
  rec[4] = static_cast<std::byte>(len);
  REQUIRE(a.seal(std::span<const std::byte, 12>(nonce), std::span(rec).first(5), inner,
                 std::span(rec).subspan(5)));
  return rec;
}

std::vector<std::byte> plain(std::uint8_t type, std::vector<std::byte> body) {
  std::vector<std::byte> r = {std::byte{type}, std::byte{3}, std::byte{3},
                              static_cast<std::byte>(body.size() >> 8),
                              static_cast<std::byte>(body.size())};
  r.insert(r.end(), body.begin(), body.end());
  return r;
}

} // namespace

// --- RFC 8448 ---------------------------------------------------------------------------

TEST_CASE("rfc 8448 protected records open with the trace keys and seal identically") {
  const auto steps = read_steps("rfc8448.txt");
  REQUIRE(steps.size() > 200);
  int opened = 0, plaintext = 0;
  std::string section;
  std::map<std::string, std::vector<std::byte>> write_secret; // per party
  std::map<std::string, std::uint64_t> seq;
  for (const auto& s : steps) {
    if (s.section != section) {
      section = s.section;
      write_secret.clear();
      seq.clear();
    }
    const std::string who = s.text.substr(0, s.text.find(' '));
    const std::string other = who == "client" ? "server" : "client";
    if (s.contains("traffic keys") && s.has("PRK")) {
      const std::string party = s.contains(" write ") ? who : other;
      write_secret[party] = hex(s["PRK"]);
      seq[party] = 0;
      continue;
    }
    if (!s.has("complete record"))
      continue;
    auto rec = hex(s["complete record"]);
    const auto payload = hex(s["payload"]);
    const auto f = frame_record(rec);
    REQUIRE(f.has_value());
    CHECK_EQ(f->size, rec.size());
    if (rec[0] != std::byte{23}) {
      // ClientHello, ServerHello, HelloRetryRequest, change_cipher_spec.
      receive_rules rules{.ccs_allowed = true};
      auto r = open_plaintext(rec, rules);
      REQUIRE(r.has_value());
      if (r->type == content_type::change_cipher_spec) {
        CHECK(r->dropped);
        receive_rules strict;
        CHECK(open_plaintext(rec, strict).error() == alert::unexpected_message);
      } else {
        CHECK(std::ranges::equal(r->content, payload));
        std::vector<std::byte> out(rec.size());
        const auto n = write_plaintext_record(r->type, payload, out, f->header.version);
        REQUIRE(n.has_value());
        CHECK(out == hex(s["complete record"]));
      }
      ++plaintext;
      continue;
    }
    REQUIRE(write_secret.count(who) == 1);
    const auto& sec = write_secret[who];
    REQUIRE(sec.size() == 32);
    const std::span<const std::byte, 32> secret_view(sec.data(), 32);
    const content_type type = s.contains("alert")       ? content_type::alert
                              : s.contains("handshake") ? content_type::handshake
                                                        : content_type::application_data;
    // Sealed again at the same sequence number: the same bytes.
    record_protection<aes128> sender(secret_view);
    sender.set_sequence(seq[who]);
    std::vector<std::byte> sealed(record_protection<aes128>::sealed_size(payload.size()));
    REQUIRE(sender.seal(type, payload, 0, sealed).has_value());
    CHECK(sealed == rec);
    // Opened in place.
    record_protection<aes128> receiver(secret_view);
    receiver.set_sequence(seq[who]);
    receive_rules rules;
    auto r = receiver.open(rec, rules);
    REQUIRE(r.has_value());
    CHECK(r->type == type);
    CHECK(!r->dropped);
    CHECK(std::ranges::equal(r->content, payload));
    CHECK_EQ(receiver.sequence(), seq[who] + 1);
    ++seq[who];
    ++opened;
  }
  // simple 7, resumed 8 (with the early data record and EndOfEarlyData), hrr 4,
  // client_auth 4, compat 4 (the last three list only the handshake records and alerts).
  CHECK_EQ(opened, 27);
  CHECK(plaintext >= 12);
}

// --- Framing ----------------------------------------------------------------------------

TEST_CASE("frame_record waits for the header and the body") {
  const auto rec = plain(22, {std::byte{1}, std::byte{2}, std::byte{3}});
  for (std::size_t n = 0; n < rec.size(); ++n) {
    const auto f = frame_record(std::span(rec).first(n));
    REQUIRE(f.has_value());
    CHECK_EQ(f->size, 0u);
    if (n >= 5)
      CHECK_EQ(f->header.length, 3);
  }
  const auto f = frame_record(rec);
  REQUIRE(f.has_value());
  CHECK_EQ(f->size, rec.size());
  CHECK(f->header.type == content_type::handshake);
}

TEST_CASE("frame_record refuses unknown content types") {
  for (int t : {0, 1, 19, 24, 25, 255}) {
    const auto rec = plain(static_cast<std::uint8_t>(t), {std::byte{1}});
    CHECK(frame_record(rec).error() == alert::unexpected_message);
  }
  for (int t : {20, 21, 22, 23})
    CHECK(frame_record(plain(static_cast<std::uint8_t>(t), {std::byte{1}})).has_value());
}

TEST_CASE("frame_record length limits: 2^14 plaintext, 2^14+256 ciphertext") {
  auto hdr = [](std::uint8_t t, std::size_t len) {
    return std::vector<std::byte>{std::byte{t}, std::byte{3}, std::byte{3},
                                  static_cast<std::byte>(len >> 8), static_cast<std::byte>(len)};
  };
  for (std::uint8_t t : {std::uint8_t{20}, std::uint8_t{21}, std::uint8_t{22}}) {
    CHECK(frame_record(hdr(t, max_plaintext)).has_value());
    CHECK(frame_record(hdr(t, max_plaintext + 1)).error() == alert::record_overflow);
  }
  CHECK(frame_record(hdr(23, max_ciphertext)).has_value());
  CHECK(frame_record(hdr(23, max_ciphertext + 1)).error() == alert::record_overflow);
  CHECK(frame_record(hdr(23, 0xffff)).error() == alert::record_overflow);
  CHECK(frame_record(hdr(22, 0)).has_value()); // refused when opened (empty handshake)
}

TEST_CASE("legacy_record_version is ignored on receipt and written as asked") {
  for (unsigned v : {0x0000u, 0x0301u, 0x0303u, 0x0304u, 0xffffu}) {
    auto rec = plain(22, {std::byte{1}});
    rec[1] = static_cast<std::byte>(v >> 8);
    rec[2] = static_cast<std::byte>(v);
    receive_rules rules;
    CHECK(open_plaintext(rec, rules).has_value());
  }
  std::byte out[6];
  const std::byte one[1] = {std::byte{1}};
  REQUIRE(write_plaintext_record(content_type::handshake, one, out).has_value());
  CHECK(out[1] == std::byte{3});
  CHECK(out[2] == std::byte{3});
  REQUIRE(write_plaintext_record(content_type::handshake, one, out, 0x0301).has_value());
  CHECK(out[2] == std::byte{1});
}

// --- Plaintext records ------------------------------------------------------------------

TEST_CASE("plaintext handshake: empty refused, 2^14 accepted, more refused") {
  receive_rules rules;
  auto empty = plain(22, {});
  CHECK(open_plaintext(empty, rules).error() == alert::unexpected_message);
  auto full = plain(22, std::vector<std::byte>(max_plaintext, std::byte{7}));
  CHECK(open_plaintext(full, rules).has_value());
  auto over = plain(22, std::vector<std::byte>(max_plaintext + 1, std::byte{7}));
  CHECK(open_plaintext(over, rules).error() == alert::record_overflow);
  auto alert_over = plain(21, std::vector<std::byte>(max_plaintext + 1, std::byte{7}));
  CHECK(open_plaintext(alert_over, rules).error() == alert::record_overflow);
}

TEST_CASE("plaintext alert must be exactly two bytes") {
  receive_rules rules;
  for (std::size_t n : {1, 3, 4}) {
    auto r = plain(21, std::vector<std::byte>(n, std::byte{2}));
    CHECK(open_plaintext(r, rules).error() == alert::decode_error);
  }
  // An empty one is unexpected_message, as an empty handshake record (RFC 8446 5.1, 5.4;
  // tlsfuzzer's test-tls13-empty-alert).
  auto empty = plain(21, {});
  CHECK(open_plaintext(empty, rules).error() == alert::unexpected_message);
  auto ok = plain(21, {std::byte{2}, std::byte{40}});
  const auto r = open_plaintext(ok, rules);
  REQUIRE(r.has_value());
  CHECK(r->type == content_type::alert);
  CHECK_EQ(r->content.size(), 2u);
}

TEST_CASE("change_cipher_spec: 0x01 dropped inside the window, refused otherwise") {
  receive_rules allowed{.ccs_allowed = true};
  receive_rules refused;
  auto ccs = plain(20, {std::byte{1}});
  auto r = open_plaintext(ccs, allowed);
  REQUIRE(r.has_value());
  CHECK(r->dropped);
  CHECK(open_plaintext(ccs, refused).error() == alert::unexpected_message);
  auto two = plain(20, {std::byte{2}});
  CHECK(open_plaintext(two, allowed).error() == alert::unexpected_message);
  auto zero = plain(20, {std::byte{0}});
  CHECK(open_plaintext(zero, allowed).error() == alert::unexpected_message);
  auto longer = plain(20, {std::byte{1}, std::byte{1}});
  CHECK(open_plaintext(longer, allowed).error() == alert::unexpected_message);
  auto empty = plain(20, {});
  CHECK(open_plaintext(empty, allowed).error() == alert::unexpected_message);
}

TEST_CASE("application_data without keys is refused unless early data is skipped") {
  receive_rules rules;
  auto app = plain(23, std::vector<std::byte>(100, std::byte{9}));
  CHECK(open_plaintext(app, rules).error() == alert::unexpected_message);
  rules.early_data_skip = 250;
  auto r = open_plaintext(app, rules);
  REQUIRE(r.has_value());
  CHECK(r->dropped);
  CHECK_EQ(rules.early_data_skip, 150u);
  REQUIRE(open_plaintext(app, rules).has_value());
  CHECK_EQ(rules.early_data_skip, 50u);
  CHECK(open_plaintext(app, rules).error() == alert::unexpected_message); // over the budget
}

TEST_CASE("write_plaintext_record refuses empty, oversized and short buffers") {
  std::vector<std::byte> out(max_plaintext + 6);
  std::vector<std::byte> big(max_plaintext + 1, std::byte{1});
  CHECK(write_plaintext_record(content_type::handshake, {}, out).error() == alert::internal_error);
  CHECK(write_plaintext_record(content_type::handshake, big, out).error() == alert::internal_error);
  CHECK(write_plaintext_record(content_type::handshake, std::span(big).first(max_plaintext), out)
            .has_value());
  CHECK(write_plaintext_record(content_type::handshake, std::span(big).first(10),
                               std::span(out).first(14))
            .error() == alert::internal_error);
  CHECK(write_plaintext_record(content_type::application_data, std::span(big).first(10), out)
            .error() == alert::internal_error);
}

TEST_CASE("open_plaintext refuses a span that is not one whole record") {
  receive_rules rules;
  auto rec = plain(22, {std::byte{1}, std::byte{2}});
  CHECK(open_plaintext(std::span(rec).first(6), rules).error() == alert::internal_error);
  rec.push_back(std::byte{0});
  CHECK(open_plaintext(rec, rules).error() == alert::internal_error);
}

// --- Protected records ------------------------------------------------------------------

namespace {
template <class S>
void round_trips() {
  const auto sec = test_secret<S>(1);
  record_protection<S> tx(sec), rx(sec);
  for (std::size_t len : {std::size_t{0}, std::size_t{1}, std::size_t{100}, max_plaintext}) {
    for (std::size_t pad : {std::size_t{0}, std::size_t{1}, std::size_t{255}}) {
      if (len + 1 + pad > max_inner_plaintext)
        continue;
      std::vector<std::byte> content(len);
      for (std::size_t i = 0; i < len; ++i)
        content[i] = static_cast<std::byte>(i * 7 + 1);
      std::vector<std::byte> rec(record_protection<S>::sealed_size(len, pad));
      const auto n = tx.seal(content_type::application_data, content, pad, rec);
      REQUIRE(n.has_value());
      CHECK_EQ(*n, rec.size());
      const auto f = frame_record(rec);
      REQUIRE(f.has_value());
      CHECK_EQ(f->size, rec.size());
      receive_rules rules;
      const auto r = rx.open(rec, rules);
      REQUIRE(r.has_value());
      CHECK(r->type == content_type::application_data);
      CHECK(std::ranges::equal(r->content, content));
    }
  }
  CHECK_EQ(tx.sequence(), rx.sequence());
}
} // namespace

TEST_CASE("round trips with each suite, every size class and padding") {
  round_trips<aes_128_gcm_sha256>();
  round_trips<aes_256_gcm_sha384>();
  round_trips<chacha20_poly1305_sha256>();
}

TEST_CASE("maximum padding: an empty content padded to 2^14 + 1 inner bytes") {
  const auto sec = test_secret<aes128>(2);
  record_protection<aes128> tx(sec), rx(sec);
  std::vector<std::byte> rec(record_protection<aes128>::sealed_size(0, max_plaintext));
  REQUIRE(tx.seal(content_type::application_data, {}, max_plaintext, rec).has_value());
  CHECK(frame_record(rec).has_value());
  receive_rules rules;
  const auto r = rx.open(rec, rules);
  REQUIRE(r.has_value());
  CHECK(r->content.empty());
  // One more byte of padding is over the inner limit.
  std::vector<std::byte> big(record_protection<aes128>::sealed_size(0, max_plaintext + 1));
  CHECK(tx.seal(content_type::application_data, {}, max_plaintext + 1, big).error() ==
        alert::internal_error);
}

TEST_CASE("seal in place gives the same record as seal from another buffer") {
  const auto sec = test_secret<aes128>(3);
  record_protection<aes128> a(sec), b(sec);
  const auto content = bytes_of("hello, record layer");
  std::vector<std::byte> one(record_protection<aes128>::sealed_size(content.size(), 3));
  std::vector<std::byte> two(one.size());
  std::memcpy(two.data() + 5, content.data(), content.size());
  REQUIRE(a.seal(content_type::application_data, content, 3, one).has_value());
  REQUIRE(b.seal(content_type::application_data, std::span(two).subspan(5, content.size()), 3, two)
              .has_value());
  CHECK(one == two);
}

TEST_CASE("seal refuses what a sender must not send") {
  const auto sec = test_secret<aes128>(4);
  record_protection<aes128> tx(sec);
  std::vector<std::byte> out(max_record + 64);
  std::vector<std::byte> big(max_plaintext + 1);
  CHECK(tx.seal(content_type::application_data, big, 0, out).error() == alert::internal_error);
  CHECK(tx.seal(content_type::application_data, std::span(big).first(max_plaintext), 1, out)
            .error() == alert::internal_error);
  CHECK(tx.seal(content_type::handshake, {}, 0, out).error() == alert::internal_error);
  CHECK(tx.seal(content_type::alert, std::span(big).first(3), 0, out).error() ==
        alert::internal_error);
  CHECK(tx.seal(content_type::change_cipher_spec, std::span(big).first(1), 0, out).error() ==
        alert::internal_error);
  CHECK(tx.seal(content_type::application_data, std::span(big).first(10), 0,
                std::span(out).first(record_protection<aes128>::sealed_size(10) - 1))
            .error() == alert::internal_error);
  CHECK_EQ(tx.sequence(), 0u); // nothing was sealed
  CHECK(tx.seal(content_type::application_data, std::span(big).first(max_plaintext), 0, out)
            .has_value());
}

TEST_CASE("every flipped bit of a protected record is refused with bad_record_mac") {
  const auto sec = test_secret<aes128>(5);
  record_protection<aes128> tx(sec);
  const auto content = bytes_of("abc");
  std::vector<std::byte> rec(record_protection<aes128>::sealed_size(content.size()));
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  // The version bytes (associated data) and every body byte.
  for (std::size_t i = 1; i < rec.size(); ++i) {
    if (i == 3 || i == 4)
      continue; // the length: a different framing, tested below
    for (int bit = 0; bit < 8; ++bit) {
      auto bad = rec;
      bad[i] ^= static_cast<std::byte>(1 << bit);
      record_protection<aes128> rx(sec);
      receive_rules rules;
      CHECK(rx.open(bad, rules).error() == alert::bad_record_mac);
      CHECK_EQ(rx.sequence(), 0u);
    }
  }
}

TEST_CASE("a record at the wrong sequence number (replayed or reordered) is refused") {
  const auto sec = test_secret<aes128>(6);
  record_protection<aes128> tx(sec), rx(sec);
  const auto content = bytes_of("x");
  std::vector<std::byte> r0(record_protection<aes128>::sealed_size(1));
  std::vector<std::byte> r1(r0.size());
  REQUIRE(tx.seal(content_type::application_data, content, 0, r0).has_value());
  REQUIRE(tx.seal(content_type::application_data, content, 0, r1).has_value());
  receive_rules rules;
  auto copy1 = r1;
  CHECK(rx.open(copy1, rules).error() == alert::bad_record_mac); // r1 before r0
  auto copy0 = r0;                                               // open decrypts in place
  REQUIRE(rx.open(copy0, rules).has_value());
  auto replay = r0;
  CHECK(rx.open(replay, rules).error() == alert::bad_record_mac); // r0 again
  CHECK(rx.open(r1, rules).has_value());
}

TEST_CASE("an unprotected alert under a read key: the peer's until its first record opens") {
  const auto sec = test_secret<aes128>(8);
  record_protection<aes128> tx(sec), rx(sec);
  std::vector<std::byte> plain_alert = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},
                                        std::byte{2},  std::byte{2}, std::byte{47}};
  receive_rules strict;
  auto a0 = plain_alert;
  CHECK(rx.open(a0, strict).error() == alert::unexpected_message);
  receive_rules rules;
  rules.plain_alert_allowed = true;
  auto a1 = plain_alert;
  const auto r = rx.open(a1, rules);
  REQUIRE(r.has_value());
  CHECK(r->type == content_type::alert);
  CHECK(!r->dropped);
  CHECK((r->content.size() == 2 && r->content[1] == std::byte{47}));
  auto three = plain_alert; // still exactly two bytes
  three.push_back(std::byte{0});
  three[4] = std::byte{3};
  CHECK(rx.open(three, rules).error() == alert::decode_error);
  const auto content = bytes_of("x");
  std::vector<std::byte> rec(record_protection<aes128>::sealed_size(1));
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  REQUIRE(rx.open(rec, rules).has_value());
  CHECK(!rules.plain_alert_allowed); // the peer has switched to its keys
  auto a2 = plain_alert;
  CHECK(rx.open(a2, rules).error() == alert::unexpected_message);
}

TEST_CASE("the nonce is the iv xor the 64-bit sequence number, big-endian") {
  const auto sec = test_secret<chacha20_poly1305_sha256>(7);
  record_protection<chacha20_poly1305_sha256> tx(sec);
  const std::uint64_t seq = 0x0102030405060708;
  tx.set_sequence(seq);
  const auto content = bytes_of("nonce");
  std::vector<std::byte> rec(record_protection<chacha20_poly1305_sha256>::sealed_size(5));
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  std::vector<std::byte> inner = content;
  inner.push_back(std::byte{23});
  CHECK(rec == seal_raw<chacha20_poly1305_sha256>(sec, seq, inner));
}

TEST_CASE("a ciphertext shorter than a tag and a type byte is refused") {
  const auto sec = test_secret<aes128>(8);
  {
    // A valid tag over an empty inner plaintext: no content type (5.4).
    auto rec = seal_raw<aes128>(sec, 0, {});
    CHECK_EQ(rec.size(), 5u + 16u);
    record_protection<aes128> rx(sec);
    receive_rules rules;
    CHECK(rx.open(rec, rules).error() == alert::unexpected_message);
  }
  for (std::size_t n : {0, 1, 15, 16}) {
    record_protection<aes128> rx(sec);
    auto rec = plain(23, std::vector<std::byte>(n, std::byte{0}));
    receive_rules rules;
    CHECK(rx.open(rec, rules).error() == alert::bad_record_mac);
  }
  // 17 bytes: an empty application_data record is valid.
  record_protection<aes128> tx(sec), rx(sec);
  std::vector<std::byte> rec(record_protection<aes128>::sealed_size(0));
  REQUIRE(tx.seal(content_type::application_data, {}, 0, rec).has_value());
  CHECK_EQ(rec.size(), 5u + 17u);
  receive_rules rules;
  CHECK(rx.open(rec, rules).has_value());
}

TEST_CASE("inner plaintext: all zeros, oversize, and each content type") {
  const auto sec = test_secret<aes128>(9);
  std::vector<std::byte> rec; // outlives each result: the content is a view into it
  auto open_inner = [&](std::vector<std::byte> inner) {
    rec = seal_raw<aes128>(sec, 0, inner);
    record_protection<aes128> rx(sec);
    receive_rules rules;
    return rx.open(rec, rules);
  };
  CHECK(open_inner(std::vector<std::byte>(10, std::byte{0})).error() == alert::unexpected_message);
  CHECK(open_inner(std::vector<std::byte>(1, std::byte{0})).error() == alert::unexpected_message);
  // 2^14 + 1 inner bytes is the limit; one more is record_overflow.
  std::vector<std::byte> at_limit(max_inner_plaintext, std::byte{0});
  at_limit[max_plaintext] = std::byte{23};
  at_limit[0] = std::byte{5};
  const auto ok = open_inner(at_limit);
  REQUIRE(ok.has_value());
  CHECK_EQ(ok->content.size(), max_plaintext);
  std::vector<std::byte> over(max_inner_plaintext + 1, std::byte{0});
  over[0] = std::byte{23};
  CHECK(open_inner(over).error() == alert::record_overflow);
  // Padding is stripped from the end to the last non-zero byte.
  std::vector<std::byte> padded = {std::byte{0}, std::byte{0}, std::byte{0x41}, std::byte{23},
                                   std::byte{0}, std::byte{0}, std::byte{0}};
  const auto p = open_inner(padded);
  REQUIRE(p.has_value());
  CHECK_EQ(p->content.size(), 3u);
  CHECK(p->content[2] == std::byte{0x41});
  // A protected change_cipher_spec, an unknown type, an empty handshake, a short alert.
  CHECK(open_inner({std::byte{1}, std::byte{20}}).error() == alert::unexpected_message);
  CHECK(open_inner({std::byte{1}, std::byte{99}}).error() == alert::unexpected_message);
  CHECK(open_inner({std::byte{22}}).error() == alert::unexpected_message);
  CHECK(open_inner({std::byte{1}, std::byte{21}}).error() == alert::decode_error);
  // A zero-length alert, padded or not: unexpected_message (5.4; test-tls13-empty-alert).
  CHECK(open_inner({std::byte{21}}).error() == alert::unexpected_message);
  CHECK(open_inner({std::byte{21}, std::byte{0}, std::byte{0}}).error() ==
        alert::unexpected_message);
  CHECK(open_inner({std::byte{1}, std::byte{0}, std::byte{0}, std::byte{21}}).error() ==
        alert::decode_error);
  const auto a = open_inner({std::byte{1}, std::byte{0}, std::byte{21}, std::byte{0}});
  REQUIRE(a.has_value());
  CHECK(a->type == content_type::alert);
  const auto h =
      open_inner({std::byte{20}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{22}});
  REQUIRE(h.has_value());
  CHECK(h->type == content_type::handshake);
}

TEST_CASE("with keys: unprotected handshake and alert refused, ccs only in the window") {
  const auto sec = test_secret<aes128>(10);
  record_protection<aes128> rx(sec);
  receive_rules rules;
  auto hs = plain(22, {std::byte{1}});
  CHECK(rx.open(hs, rules).error() == alert::unexpected_message);
  auto al = plain(21, {std::byte{1}, std::byte{0}});
  CHECK(rx.open(al, rules).error() == alert::unexpected_message);
  auto ccs = plain(20, {std::byte{1}});
  CHECK(rx.open(ccs, rules).error() == alert::unexpected_message);
  rules.ccs_allowed = true;
  const auto r = rx.open(ccs, rules);
  REQUIRE(r.has_value());
  CHECK(r->dropped);
  CHECK_EQ(rx.sequence(), 0u); // a dropped record takes no sequence number
  auto bad_ccs = plain(20, {std::byte{2}});
  CHECK(rx.open(bad_ccs, rules).error() == alert::unexpected_message);
  auto big = plain(23, std::vector<std::byte>(max_ciphertext + 1));
  CHECK(rx.open(big, rules).error() == alert::record_overflow);
}

TEST_CASE("rejected early data: undecryptable records skipped within the budget") {
  const auto early = test_secret<aes128>(11);
  const auto hs = test_secret<aes128>(12);
  record_protection<aes128> client_early(early), client_hs(hs), server_hs(hs);
  const auto content = bytes_of("0-rtt data the server rejected");
  std::vector<std::byte> e0(record_protection<aes128>::sealed_size(content.size()));
  std::vector<std::byte> e1(e0.size());
  REQUIRE(client_early.seal(content_type::application_data, content, 0, e0).has_value());
  REQUIRE(client_early.seal(content_type::application_data, content, 0, e1).has_value());
  receive_rules rules{.early_data_skip = static_cast<std::uint32_t>(e0.size() - 5 + 10)};
  const auto s0 = server_hs.open(e0, rules);
  REQUIRE(s0.has_value());
  CHECK(s0->dropped);
  // The second does not fit the rest of the budget.
  CHECK(server_hs.open(e1, rules).error() == alert::unexpected_message);
  // A budget that fits both, then the client's handshake record ends the skipping.
  rules.early_data_skip = 1000;
  REQUIRE(client_early.seal(content_type::application_data, content, 0, e1).has_value());
  CHECK(server_hs.open(e1, rules)->dropped);
  const auto fin = bytes_of("finished");
  std::vector<std::byte> h0(record_protection<aes128>::sealed_size(fin.size()));
  REQUIRE(client_hs.seal(content_type::handshake, fin, 0, h0).has_value());
  const auto r = server_hs.open(h0, rules);
  REQUIRE(r.has_value());
  CHECK(r->type == content_type::handshake);
  CHECK_EQ(rules.early_data_skip, 0u);
  // After that, a record that fails is bad_record_mac.
  REQUIRE(client_early.seal(content_type::application_data, content, 0, e1).has_value());
  CHECK(server_hs.open(e1, rules).error() == alert::bad_record_mac);
}

TEST_CASE("sequence numbers stop before wrapping: 2^64 - 2 is the last record") {
  const auto sec = test_secret<chacha20_poly1305_sha256>(13);
  record_protection<chacha20_poly1305_sha256> tx(sec), rx(sec);
  constexpr auto max = std::numeric_limits<std::uint64_t>::max();
  tx.set_sequence(max - 1);
  rx.set_sequence(max - 1);
  const auto content = bytes_of("last");
  std::vector<std::byte> rec(record_protection<chacha20_poly1305_sha256>::sealed_size(4));
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  receive_rules rules;
  REQUIRE(rx.open(rec, rules).has_value());
  CHECK_EQ(tx.sequence(), max);
  CHECK(tx.seal(content_type::application_data, content, 0, rec).error() == alert::internal_error);
  const std::byte inner[2] = {std::byte{1}, std::byte{23}};
  auto again = seal_raw<chacha20_poly1305_sha256>(sec, max, inner);
  CHECK(rx.open(again, rules).error() == alert::unexpected_message);
}

TEST_CASE("aes-gcm keys stop at 2^24.5 records; key_update_due at half") {
  const auto sec = test_secret<aes128>(14);
  record_protection<aes128> tx(sec);
  const auto content = bytes_of("k");
  std::vector<std::byte> rec(record_protection<aes128>::sealed_size(1));
  tx.set_sequence(aes_gcm_max_records / 2 - 1);
  CHECK(!tx.key_update_due());
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  CHECK(tx.key_update_due());
  tx.set_sequence(aes_gcm_max_records - 1);
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  CHECK(tx.seal(content_type::application_data, content, 0, rec).error() == alert::internal_error);
  // ChaCha20-Poly1305 has no limit below the sequence number's.
  record_protection<chacha20_poly1305_sha256> cc(test_secret<chacha20_poly1305_sha256>(1));
  cc.set_sequence(aes_gcm_max_records);
  std::vector<std::byte> crec(record_protection<chacha20_poly1305_sha256>::sealed_size(1));
  CHECK(cc.seal(content_type::application_data, content, 0, crec).has_value());
  CHECK(!cc.key_update_due());
}

TEST_CASE("key update: both sides move to the next secret; old-key records fail") {
  const auto sec = test_secret<aes_256_gcm_sha384>(15);
  record_protection<aes_256_gcm_sha384> tx(sec), rx(sec);
  const auto content = bytes_of("after update");
  std::vector<std::byte> old_rec(record_protection<aes_256_gcm_sha384>::sealed_size(12));
  tx.set_sequence(41);
  REQUIRE(tx.seal(content_type::application_data, content, 0, old_rec).has_value());
  tx.update_key();
  CHECK_EQ(tx.sequence(), 0u);
  std::vector<std::byte> rec(old_rec.size());
  REQUIRE(tx.seal(content_type::application_data, content, 0, rec).has_value());
  // The next secret is the one next_traffic_secret derives.
  const auto next = next_traffic_secret<crypto::sha384>(sec);
  record_protection<aes_256_gcm_sha384> direct(next.view());
  auto copy = rec;
  receive_rules rules;
  CHECK(direct.open(copy, rules).has_value());
  rx.set_sequence(41);
  rx.update_key();
  CHECK(rx.open(rec, rules).has_value());
  record_protection<aes_256_gcm_sha384> rx2(sec);
  rx2.update_key();
  CHECK(rx2.open(old_rec, rules).error() == alert::bad_record_mac);
}

TEST_CASE("the suite list dispatches only to its suites") {
  using one = suite_list<chacha20_poly1305_sha256>;
  CHECK(one::contains(0x1303));
  CHECK(!one::contains(0x1301));
  int seen = 0;
  CHECK(default_suites::visit(0x1302, [&](auto s) { seen = decltype(s)::code; }));
  CHECK_EQ(seen, 0x1302);
  CHECK(!one::visit(0x1301, [&](auto) { seen = 0; }));
  CHECK_EQ(seen, 0x1302);
  CHECK_EQ(default_suites::codes[0], 0x1301);
}

namespace {

// What raise_alert threw for `a`: the kind's name, the failure's code, whether it is the
// alert (domain and detail).
struct raised {
  std::string kind;
  errc code{};
  bool is_alert = false;
};

raised raise_of(alert a) {
  void (*volatile raise)(alert) = &raise_alert;
  try {
    raise(a);
  } catch (const authentication_failure& f) {
    return {"authentication_failure", f.code(), f.is(a)};
  } catch (const protocol_failure& f) {
    return {"protocol_failure", f.code(), f.is(a)};
  } catch (const connection_failure& f) {
    return {"connection_failure", f.code(), f.is(a)};
  } catch (const vtr::failure& f) {
    return {"other", f.code(), f.is(a)};
  }
  return {};
}

} // namespace

TEST_CASE("each alert raises its class's kind with the alert as the detail") {
  const alert authentication[] = {alert::bad_record_mac,
                                  alert::bad_certificate,
                                  alert::unsupported_certificate,
                                  alert::certificate_revoked,
                                  alert::certificate_expired,
                                  alert::certificate_unknown,
                                  alert::unknown_ca,
                                  alert::access_denied,
                                  alert::decrypt_error,
                                  alert::bad_certificate_status_response,
                                  alert::unknown_psk_identity,
                                  alert::certificate_required};
  const alert protocol[] = {
      alert::unexpected_message,    alert::record_overflow,        alert::handshake_failure,
      alert::illegal_parameter,     alert::decode_error,           alert::protocol_version,
      alert::insufficient_security, alert::inappropriate_fallback, alert::missing_extension,
      alert::unsupported_extension, alert::unrecognized_name,      alert::no_application_protocol};
  const alert ended[] = {alert::close_notify, alert::user_canceled, alert::internal_error};
  for (const alert a : authentication) {
    CHECK(to_errc(a) == errc::authentication);
    const raised r = raise_of(a);
    CHECK_EQ(r.kind, "authentication_failure");
    CHECK(r.code == errc::authentication);
    CHECK(r.is_alert);
  }
  for (const alert a : protocol) {
    CHECK(to_errc(a) == errc::protocol_violation);
    const raised r = raise_of(a);
    CHECK_EQ(r.kind, "protocol_failure");
    CHECK(r.code == errc::protocol_violation);
    CHECK(r.is_alert);
  }
  for (const alert a : ended) {
    CHECK(to_errc(a) == errc::connection_aborted);
    const raised r = raise_of(a);
    CHECK_EQ(r.kind, "connection_failure");
    CHECK(r.code == errc::connection_aborted);
    CHECK(r.is_alert);
  }
}

TEST_CASE("an alert failure describes itself by the alert's name") {
  void (*volatile raise)(alert) = &raise_alert;
  std::string what;
  try {
    raise(alert::certificate_expired);
  } catch (const vtr::failure& f) {
    what = f.what();
    CHECK(f.domain() == &alert_domain);
    CHECK_EQ(f.detail(), 45u);
  }
  CHECK_EQ(what, "certificate_expired");
  CHECK_EQ(std::string(alert_name(alert::no_application_protocol)), "no_application_protocol");
  CHECK_EQ(std::string(alert_name(static_cast<alert>(99))), "unknown alert");
}
