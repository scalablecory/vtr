#include "secure.hpp"

#include <cerrno>
#include <cstdio>
#include <memory>
#include <system_error>
#include <vtr/core/failure.hpp>

namespace load {

namespace {

// Also of one that was cut short: its refusal then says what a whole one is.
bool looks_like_fingerprint(std::string_view typed) {
  return typed.starts_with("SHA-256 ") ||
         (typed.contains(':') &&
          typed.find_first_not_of("0123456789ABCDEFabcdef:") == std::string_view::npos);
}

struct closes_file {
  void operator()(std::FILE* file) const noexcept { (void)std::fclose(file); }
};

// The first bytes of the file, one more than a list of certificates may have at most.
std::expected<std::string, std::string> read_file(const std::string& name) {
  const std::unique_ptr<std::FILE, closes_file> file(std::fopen(name.c_str(), "rb"));
  std::string text;
  while (file != nullptr) {
    char some[4096];
    const std::size_t got = std::fread(some, 1, sizeof some, file.get());
    text.append(some, got);
    if (text.size() > vtr::x509::max_pem_text)
      return text;
    if (got == sizeof some)
      continue;
    if (std::ferror(file.get()) != 0)
      break;
    return text;
  }
  return std::unexpected("--trust " + name + ": " + std::generic_category().message(errno));
}

} // namespace

std::expected<belief, std::string> read_belief(std::string_view name, std::string_view text) {
  auto read = vtr::x509::read_pem(text);
  if (!read)
    return std::unexpected("--trust " + std::string(name) + ", line " +
                           std::to_string(read.error().line) + ": " +
                           std::string(vtr::x509::describe(read.error())));
  belief out;
  out.exactly = vtr::tls::exact_certificate(read->encoded().front());
  out.authorities = *std::move(read);
  return out;
}

std::expected<belief, std::string> read_trust(const std::string& typed) {
  if (typed.empty())
    return belief{};
  if (looks_like_fingerprint(typed)) {
    try {
      belief out;
      out.exactly = vtr::tls::exact_certificate(typed);
      return out;
    } catch (const vtr::invalid_argument&) {
      return std::unexpected("--trust takes a certificate's SHA-256 fingerprint whole: 32 pairs of "
                             "digits with colons between them, not \"" +
                             typed + "\"");
    }
  }
  const auto text = read_file(typed);
  if (!text)
    return std::unexpected(text.error());
  return read_belief(typed, *text);
}

} // namespace load
