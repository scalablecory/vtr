// Fuzzes read_pem with a file that somebody was given. The input is read as a text, strictly
// and with what is damaged left out: both must end with views into the list's own bytes, and
// where the strict reader takes a text the other one takes the same certificates and leaves
// none out. A refusal names a line that the text has. Then the input is taken as DER and
// written as PEM, with the line length and line end that its first byte chooses: read_pem must
// take it when the parser does, and give the same bytes back.
#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/x509/pem.hpp>

namespace {

using namespace vtr::x509;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

void check(const certificate_list& list) {
  const auto certs = list.certificates();
  const auto der = list.encoded();
  require(certs.size() == der.size() && certs.size() <= max_pem_certificates);
  for (std::size_t i = 0; i < certs.size(); ++i) {
    require(certs[i].der.data() == der[i].data() && certs[i].der.size() == der[i].size());
    // The bytes are there: each is read, and parsing them again gives the same subject.
    const auto again = parse_trust_anchor(der[i]);
    require(again && again->subject.data() == certs[i].subject.data());
    for (const std::string_view name : certs[i].dns_names())
      require(name.data() >= der::as_chars(der[i]).data() &&
              name.data() + name.size() <= der::as_chars(der[i]).data() + der[i].size());
  }
}

void read(std::string_view text) {
  const auto strict = read_pem(text);
  const auto bundle = read_pem_bundle(text);
  if (strict) {
    check(*strict);
    require(bundle && bundle->left_out() == 0 && !strict->certificates().empty());
    require(std::ranges::equal(strict->encoded(), bundle->encoded(),
                               [](bytes a, bytes b) { return der::equal(a, b); }));
  } else {
    const auto lines = 1 + std::ranges::count(text, '\n') + std::ranges::count(text, '\r');
    require(strict.error().line >= 1 && strict.error().line <= static_cast<std::size_t>(lines) &&
            !describe(strict.error()).empty());
  }
  if (bundle)
    check(*bundle);
}

std::string write(bytes der, std::size_t width, std::string_view eol) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string text;
  for (std::size_t i = 0; i < der.size(); i += 3) {
    unsigned three = 0;
    for (std::size_t j = 0; j < 3; ++j)
      three = (three << 8) | (i + j < der.size() ? std::to_integer<unsigned>(der[i + j]) : 0);
    for (std::size_t j = 0; j < 4; ++j)
      text += i + j > der.size() ? '=' : digits[(three >> (18 - 6 * j)) & 63];
  }
  std::string out = "-----BEGIN CERTIFICATE-----";
  for (std::size_t i = 0; i < text.size(); i += width)
    (out += eol) += std::string_view(text).substr(i, width);
  return ((out += eol) += "-----END CERTIFICATE-----") += eol;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const auto in = std::as_bytes(std::span(data, size));
  read(der::as_chars(in));

  const bytes der = in.subspan(1);
  constexpr std::string_view eols[] = {"\n", "\r\n", "\r", " \n\t"};
  const auto list = read_pem(write(der, 1 + data[0] / 4u, eols[data[0] % 4u]));
  require(list.has_value() == parse_trust_anchor(der).has_value());
  if (list)
    require(der::equal(list->encoded()[0], der));
  return 0;
}
