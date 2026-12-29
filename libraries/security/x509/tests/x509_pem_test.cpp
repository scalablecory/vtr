// read_pem on what people download and edit: line ends, text around the blocks, several
// certificates, keys, half a file; each refusal with its line and its sentence. And
// read_pem_chain, certificate_list and certificate::dns_names.
#include "support.hpp"
#include <algorithm>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/pem.hpp>
#include <vtr/x509/pem_chain.hpp>

using namespace vtr;
using namespace vtr::x509;
using x509::testing::der_of;
using why = pem_refusal;

namespace {

std::string block(bytes der, std::string_view eol = "\n", std::string_view indent = "") {
  return x509::testing::pem_block("CERTIFICATE", der, eol, indent);
}

std::string leaf() { return block(der_of("leaf")); }

// From a copy of exactly its size, so that ASan sees a read past the end. The copy is gone
// when the list is looked at.
std::expected<certificate_list, pem_error> read(std::string_view text) {
  const std::unique_ptr<char[]> exact(new char[text.size()]);
  std::ranges::copy(text, exact.get());
  return read_pem({exact.get(), text.size()});
}

// The certificates of `text` are these, in this order, by name.
bool holds(std::string_view text, std::initializer_list<const char*> names) {
  const auto list = read(text);
  if (!list || list->certificates().size() != names.size() ||
      list->encoded().size() != names.size() || list->left_out() != 0)
    return false;
  std::size_t i = 0;
  for (const char* name : names) {
    const bytes got = list->certificates()[i].der, der = list->encoded()[i];
    if (!std::ranges::equal(got, der_of(name)) || got.data() != der.data())
      return false;
    ++i;
  }
  return true;
}

// The refusal of `text`, as REASON:LINE by the numbers of the enum.
bool refused(std::string_view text, why reason, std::size_t line) {
  const auto list = read(text);
  if (list)
    return false;
  if (list.error().why != reason || list.error().line != line)
    std::printf("refused for %d in line %zu\n", static_cast<int>(list.error().why),
                list.error().line);
  return list.error().why == reason && list.error().line == line;
}

std::string replaced(std::string text, std::string_view from, std::string_view to) {
  const auto at = text.find(from);
  REQUIRE(at != std::string::npos);
  return text.replace(at, from.size(), to);
}

// `text` with the character at `column` of `line`, both from 1, made `c`.
std::string changed(std::string text, std::size_t line, std::size_t column, char c) {
  std::size_t at = 0;
  while (--line != 0)
    at = text.find('\n', at) + 1;
  text[at + column - 1] = c;
  return text;
}

const std::string key = "-----BEGIN PRIVATE KEY-----\nMC4CAQAw\n-----END PRIVATE KEY-----\n";

} // namespace

TEST_CASE("one certificate and a chain are read in the order of the file") {
  CHECK(holds(leaf(), {"leaf"}));
  CHECK(holds(leaf() + block(der_of("ica")) + block(der_of("root")), {"leaf", "ica", "root"}));
  // The three lengths of the last group: no pad, one and two.
  bool lengths[3] = {};
  for (const char* name : {"leaf", "ica", "root", "leaf384", "leaf_ed25519", "leaf2", "leaf3"}) {
    lengths[der_of(name).size() % 3] = true;
    CHECK(holds(block(der_of(name)), {name}));
  }
  CHECK(lengths[0] && lengths[1] && lengths[2]);
}

TEST_CASE("lines may end in LF, CRLF or CR, be indented, and the last may have no end") {
  CHECK(holds(block(der_of("leaf"), "\r\n") + block(der_of("ica"), "\r\n"), {"leaf", "ica"}));
  CHECK(holds(block(der_of("leaf"), "\r"), {"leaf"}));
  CHECK(holds(block(der_of("leaf"), " \t\n", "    "), {"leaf"}));
  CHECK(holds(block(der_of("leaf"), "\n\n"), {"leaf"}));
  std::string open = leaf();
  open.pop_back();
  CHECK(holds(open, {"leaf"}));
  CHECK(holds("\xef\xbb\xbf" + leaf(), {"leaf"})); // a byte order mark
  CHECK(holds(replaced(leaf(), "MII", "M I\tI"), {"leaf"}));
  // CRLF is one line's end, not two.
  CHECK(refused("a\r\nb\r\n-----BEGIN CERTIFICATE-----\r\nMIIB\r\n", why::cut_off, 3));
}

TEST_CASE("text around the blocks and blocks of other kinds are passed over") {
  CHECK(holds("subject=CN = example.com\nissuer=CN = An Authority\n---\n" + leaf() +
                  "\nThe one below signs it:\n" + block(der_of("ica")) + "SSL-Session: none",
              {"leaf", "ica"}));
  CHECK(holds(key + leaf(), {"leaf"}));
  CHECK(holds(leaf() + key, {"leaf"}));
  // What is no base64 inside another block is nobody's business here.
  CHECK(holds(replaced(key, "MC4C", "!!!!") + leaf(), {"leaf"}));
}

TEST_CASE("a file without a certificate says what it is, with the line") {
  CHECK(refused("", why::no_certificate, 1));
  CHECK(refused("<html><body>404 Not Found</body></html>\n", why::no_certificate, 1));
  CHECK(refused("My key\n" + key, why::private_key, 2));
  CHECK(refused(replaced(key, "PRIVATE", "RSA PRIVATE"), why::private_key, 1));
  CHECK(refused("-----BEGIN CERTIFICATE REQUEST-----\nMIIB\n", why::request, 1));
  CHECK(refused("-----BEGIN PKCS7-----\nMIIB\n-----END PKCS7-----\n", why::other_block, 1));
  // A key is said first: whoever sent the file wants to know.
  CHECK(refused("-----BEGIN EC PARAMETERS-----\nBggq\n-----END EC PARAMETERS-----\n" + key,
                why::private_key, 4));
  CHECK(refused(key + "-----BEGIN PKCS7-----\n", why::private_key, 1));
  CHECK(refused("-----BEGIN PKCS7-----\n-----BEGIN PUBLIC KEY-----\n", why::other_block, 1));
}

TEST_CASE("a key that is locked with a password is told from one that is not") {
  CHECK(refused("\n-----BEGIN ENCRYPTED PRIVATE KEY-----\nMIIB\n", why::locked_key, 2));
  constexpr std::string_view old = "-----BEGIN RSA PRIVATE KEY-----\r\n"
                                   "Proc-Type: 4,ENCRYPTED\r\n"
                                   "DEK-Info: AES-256-CBC,00\r\n\r\nMIIB\r\n";
  CHECK(refused(replaced(std::string(old), "KEY-----\r\n", "KEY-----\n"), why::locked_key, 1));
  CHECK(refused(old, why::locked_key, 1));
  const auto list = read_pem(old);
  REQUIRE(!list);
  CHECK_EQ(describe(list.error()),
           "this key is locked with a password: a certificate was wanted, which never is");
}

TEST_CASE("a file in another form is told apart from one without a certificate") {
  CHECK(refused(der::as_chars(der_of("leaf")), why::binary, 1));
  std::string wide = "\xff\xfe";
  for (const char c : leaf())
    (wide += c) += '\0';
  CHECK(refused(wide, why::utf16, 1));
  CHECK(refused("\xfe\xff", why::utf16, 1));
  // A text that begins with the digit 0, which is a SEQUENCE's first byte.
  CHECK(holds("0 errors\n" + leaf(), {"leaf"}));
  CHECK(refused("0", why::no_certificate, 1));
}

TEST_CASE("half a certificate refuses the file, at the line where it begins") {
  const std::string text = leaf();
  const std::string head = text.substr(0, text.size() / 2);
  CHECK(refused("one\n" + head, why::cut_off, 2));
  CHECK(refused("one\n" + head + "\n" + text, why::cut_off, 2));
  CHECK(refused("one\n" + head + "\n" + key, why::cut_off, 2));
  // The other half: an end whose beginning is missing, though a whole one follows.
  CHECK(refused("MIIB\n-----END CERTIFICATE-----\n" + text, why::cut_off, 2));
}

TEST_CASE("a damaged certificate refuses the file, at the line that is wrong") {
  const std::string text = leaf();
  CHECK(refused("one\n" + changed(text, 4, 10, '*'), why::damaged, 5));
  CHECK(refused(changed(text, 4, 10, '='), why::damaged, 4));
  // The dashes: one too few at either end, none, and everything in one line.
  CHECK(refused(replaced(text, "CATE-----", "CATE----"), why::damaged, 1));
  CHECK(refused(replaced(text, "CATE-----", "CATE"), why::damaged, 1));
  CHECK(refused("-----BEGIN CERTIFICATE----- MIIB -----END CERTIFICATE-----", why::damaged, 1));
  CHECK(refused("-----BEGIN CERTIFICATE-----\nMIIB\n-----END CERTIFICATE----\n", why::damaged, 3));
  // A lost line: base64 as it should be, and no DER.
  const auto lost = read(replaced(text, text.substr(text.find('\n') + 66, 65), ""));
  REQUIRE(!lost);
  CHECK(lost.error().why == why::damaged);
  CHECK_EQ(lost.error().line, 1u);
  CHECK(to_alert(lost.error().cause) == alert::decode_error);
  CHECK(refused("-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----\n", why::damaged, 1));
}

TEST_CASE("base64 must end as it should: its pads, and no bits that say nothing") {
  // Four bytes: a SEQUENCE of INTEGER 0's first two, so only `cause` tells how far it came.
  const auto cause_of = [](std::string_view body) {
    const auto list =
        read("-----BEGIN CERTIFICATE-----\n" + std::string(body) + "\n-----END CERTIFICATE-----\n");
    REQUIRE(!list);
    CHECK(list.error().why == why::damaged);
    return list.error().cause;
  };
  CHECK(cause_of("BQAFAA==") == error::unexpected_tag); // NULL, NULL: decoded, and no SEQUENCE
  CHECK(cause_of("BQAF") == error::unexpected_tag);
  CHECK(cause_of("BQAFAAU=") == error::unexpected_tag);
  // These never come to the parser, so the cause stays at its first value.
  for (const char* body : {"BQAFAA", "BQAFAA=", "BQAFAA===", "BQAFAB==", "BQAFAAV=", "BQAFAAU",
                           "BQAFA", "BQAFA===", "BQAF=", "BQAF===="})
    CHECK(cause_of(body) == error{});
}

TEST_CASE("a whole certificate outside of what is read says so, with the parser's reason") {
  const auto unknown = read(block(der_of("ica_unknown_critical")));
  REQUIRE(!unknown);
  CHECK(unknown.error() == pem_error{why::not_accepted, 1, error::unknown_critical_extension});
  CHECK_EQ(to_string(unknown.error().cause), "unknown_critical_extension");
}

TEST_CASE("a certificate of version 1 is read, as old authorities have it") {
  CHECK(!parse(der_of("root_v1")));
  CHECK(holds(block(der_of("root_v1")), {"root_v1"}));
}

TEST_CASE("each limit holds at its value and one over") {
  std::string text = leaf();
  text.append(max_pem_text - text.size(), '\n');
  CHECK(holds(text, {"leaf"}));
  CHECK(refused(text + "\n", why::too_large, 1));

  const std::string one = block(der_of("leaf_ed25519"));
  const auto lines = static_cast<std::size_t>(std::ranges::count(one, '\n'));
  std::string many;
  for (std::size_t i = 0; i < max_pem_certificates; ++i)
    many += one;
  REQUIRE(many.size() + one.size() <= max_pem_text);
  const auto full = read(many);
  REQUIRE(full.has_value());
  CHECK_EQ(full->certificates().size(), max_pem_certificates);
  CHECK(std::ranges::all_of(
      full->encoded(), [](bytes der) { return std::ranges::equal(der, der_of("leaf_ed25519")); }));
  CHECK(refused(many + one, why::too_many, lines * max_pem_certificates + 1));
}

TEST_CASE("a list for a system leaves out what cannot be read, and counts it") {
  const std::string good = block(der_of("root")), text = leaf();
  const auto left_out = [&](std::string_view bad) {
    const auto list = read_pem_bundle(good + std::string(bad) + good);
    REQUIRE(list.has_value());
    CHECK_EQ(list->certificates().size(), 2u);
    CHECK(std::ranges::equal(list->encoded()[1], der_of("root")));
    return list->left_out();
  };
  CHECK_EQ(left_out(""), 0u);
  CHECK_EQ(left_out(key), 0u);
  CHECK_EQ(left_out(block(der_of("ica_unknown_critical"))), 1u);
  CHECK_EQ(left_out(changed(text, 3, 1, '*')), 1u); // its other lines and its end are not more
  CHECK_EQ(left_out(changed(changed(text, 3, 1, '*'), 5, 1, '*')), 1u);
  CHECK_EQ(left_out(text.substr(0, 65 + 28) + "\n"), 1u);            // the next begins at once
  CHECK_EQ(left_out(replaced(text, "CATE-----", "CATE----")), 1u);   // a damaged beginning
  CHECK_EQ(left_out(replaced(text, "END CERT", "END OF CERT")), 1u); // a damaged end
  CHECK_EQ(left_out("-----END CERTIFICATE-----\n"), 1u);
  CHECK_EQ(left_out("-----BEGIN CERTIFICATE-----\nA\n-----END CERTIFICATE-----\n"), 1u);
  CHECK_EQ(left_out(changed(text, 3, 1, '*') + changed(text, 3, 1, '*')), 2u);

  const auto cut = read_pem_bundle(good + text.substr(0, 300));
  REQUIRE(cut.has_value());
  CHECK_EQ(cut->certificates().size(), 1u);
  CHECK_EQ(cut->left_out(), 1u);
  const auto none = read_pem_bundle("no block");
  REQUIRE(none.has_value());
  CHECK(none->certificates().empty());
  const auto binary = read_pem_bundle(der::as_chars(der_of("leaf")));
  REQUIRE(!binary);
  CHECK(binary.error().why == why::binary);
}

TEST_CASE("a list keeps its views through a move and through its own growth") {
  certificate_list list;
  for (int i = 0; i < 40; ++i) {
    std::vector<std::byte> gone(der_of(i % 2 == 0 ? "leaf" : "ica").begin(),
                                der_of(i % 2 == 0 ? "leaf" : "ica").end());
    REQUIRE(list.add(gone).has_value());
  }
  const auto certs = list.certificates();
  const auto bad = list.add(std::as_bytes(std::span("no DER")));
  CHECK(!bad);
  CHECK_EQ(list.certificates().size(), 40u);
  const certificate_list moved = std::move(list);
  CHECK(moved.certificates().data() == certs.data());
  for (std::size_t i = 0; i < certs.size(); ++i)
    CHECK(std::ranges::equal(certs[i].der, der_of(i % 2 == 0 ? "leaf" : "ica")) &&
          certs[i].der.data() == moved.encoded()[i].data());
  CHECK(list.certificates().empty() && list.encoded().empty()); // NOLINT(bugprone-use-after-move)
  REQUIRE(list.add(der_of("leaf")).has_value());                // and can be used again
  CHECK_EQ(list.certificates().size(), 1u);
}

TEST_CASE("dns_names gives the DNS names of a certificate, in order, and nothing else") {
  static_assert(std::ranges::forward_range<dns_name_range>);
  const auto names = [](const char* of) {
    const auto cert = parse_trust_anchor(der_of(of));
    REQUIRE(cert.has_value());
    std::string all;
    for (const std::string_view name : cert->dns_names())
      (all += name) += ' ';
    return all;
  };
  CHECK_EQ(names("leaf"), "example.com www.example.com *.wild.example.com ");
  CHECK_EQ(names("root"), "");
  // Two equal names after each other are two, and an address between is passed over.
  constexpr std::string_view san("\x82\x01"
                                 "a\x87\x04\x7f\x00\x00\x01\x82\x01"
                                 "a\x82\x02"
                                 "bc\x81\x01x",
                                 18);
  std::string all;
  for (const auto name : dns_name_range(std::as_bytes(std::span(san))))
    (all += name) += ' ';
  CHECK_EQ(all, "a a bc ");
}

TEST_CASE("each refusal has a sentence of its own") {
  std::vector<std::string_view> seen;
  for (int i = 0; describe({static_cast<why>(i)}) != "unknown"; ++i) {
    const auto text = describe({static_cast<why>(i)});
    CHECK(text.size() > 20);
    CHECK(!std::ranges::contains(seen, text));
    seen.push_back(text);
  }
  CHECK(seen.size() > static_cast<std::size_t>(why::no_chain_room));
}

namespace {

// read_pem_chain into room of exactly these sizes, so that ASan sees a write past them.
struct chain_read {
  chain_read(std::string_view text, std::size_t room_size, std::size_t most)
      : room(new std::byte[room_size]), places(most) {
    const std::unique_ptr<char[]> exact(new char[text.size()]);
    std::ranges::copy(text, exact.get());
    got = read_pem_chain({exact.get(), text.size()}, {room.get(), room_size}, places);
  }
  bool holds(std::initializer_list<const char*> names) const {
    if (!got || *got != names.size())
      return false;
    std::size_t i = 0;
    for (const char* name : names)
      if (!std::ranges::equal(places[i++], der_of(name)))
        return false;
    return true;
  }
  std::unique_ptr<std::byte[]> room;
  std::vector<bytes> places;
  std::expected<std::size_t, pem_error> got = 0;
};

} // namespace

TEST_CASE("a chain is read into the caller's room, in the order of the file") {
  const std::string both = leaf() + block(der_of("ica"));
  const std::size_t size = der_of("leaf").size() + der_of("ica").size();
  CHECK(chain_read(both, size, 2).holds({"leaf", "ica"}));
  CHECK(chain_read("\xef\xbb\xbf" + key + both, size + 9, 5).holds({"leaf", "ica"}));
  // What read_pem refuses, with its line.
  const auto refusal = [&](std::string_view text) { return chain_read(text, 9000, 8).got.error(); };
  CHECK(refusal(key) == pem_error{why::private_key, 1});
  CHECK(refusal("a\n" + both.substr(0, 400)) == pem_error{why::cut_off, 2});
  CHECK(refusal(der::as_chars(der_of("leaf"))).why == why::binary);
  CHECK(refusal(block(der_of("ica_unknown_critical"))) ==
        pem_error{why::not_accepted, 1, error::unknown_critical_extension});
}

TEST_CASE("a chain that does not fit is refused, at the certificate that is too much") {
  const std::string first = leaf(), both = first + block(der_of("ica"));
  const std::size_t size = der_of("leaf").size() + der_of("ica").size();
  const auto second = 1 + static_cast<std::size_t>(std::ranges::count(first, '\n'));
  const chain_read short_room(both, size - 1, 2), short_list(both, size, 1);
  REQUIRE(!short_room.got);
  CHECK(short_room.got.error() == pem_error{why::no_chain_room, second});
  REQUIRE(!short_list.got);
  CHECK(short_list.got.error() == pem_error{why::no_chain_room, second});
}
